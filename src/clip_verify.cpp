#include "clip_verify.h"
#include "config.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <vector>

namespace {

struct File {
  FILE* f = nullptr;
  explicit File(const std::string& p) { f = _wfopen(widen(p).c_str(), L"rb"); }
  ~File() { if (f) fclose(f); }
  bool read(void* dst, size_t n) { return f && fread(dst, 1, n, f) == n; }
  bool seek(uint64_t pos) { return f && _fseeki64(f, (long long)pos, SEEK_SET) == 0; }
};

uint64_t fileSize(const std::string& p) {
  WIN32_FILE_ATTRIBUTE_DATA d;
  if (!GetFileAttributesExW(widen(p).c_str(), GetFileExInfoStandard, &d)) return 0;
  return (uint64_t(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
}

uint64_t be(const uint8_t* b, int n) {
  uint64_t v = 0;
  for (int i = 0; i < n; ++i) v = (v << 8) | b[i];
  return v;
}

// Walks the sample tables inside moov. Adds up every sample size (stsz) and
// finds the furthest chunk offset (stco/co64). ffmpeg writes mdat with size 0
// ("to end of file") when fast start moves moov to the front, so the box
// chain alone cannot show truncation; the index can.
struct IndexScan {
  uint64_t sampleBytes = 0, maxChunkOffset = 0, minChunkOffset = UINT64_MAX;
  int tables = 0;
  bool bad = false;
};

void scanBoxes(const uint8_t* p, uint64_t n, IndexScan& out) {
  uint64_t pos = 0;
  while (pos + 8 <= n && !out.bad) {
    uint64_t len = be(p + pos, 4), hdr = 8;
    if (len == 1) {
      if (pos + 16 > n) { out.bad = true; return; }
      len = be(p + pos + 8, 8);
      hdr = 16;
    } else if (len == 0) {
      len = n - pos;
    }
    if (len < hdr || len > n - pos) { out.bad = true; return; }
    const uint8_t* b = p + pos + hdr;
    const uint64_t bl = len - hdr;
    const char* t = reinterpret_cast<const char*>(p + pos + 4);
    if (!std::memcmp(t, "trak", 4) || !std::memcmp(t, "mdia", 4) || !std::memcmp(t, "minf", 4) ||
        !std::memcmp(t, "stbl", 4)) {
      scanBoxes(b, bl, out);
    } else if (!std::memcmp(t, "stsz", 4) && bl >= 12) {
      uint64_t fixed = be(b + 4, 4), count = be(b + 8, 4);
      if (fixed) out.sampleBytes += fixed * count;
      else if (12 + count * 4 > bl) out.bad = true;
      else for (uint64_t i = 0; i < count; ++i) out.sampleBytes += be(b + 12 + i * 4, 4);
      ++out.tables;
    } else if ((!std::memcmp(t, "stco", 4) || !std::memcmp(t, "co64", 4)) && bl >= 8) {
      const int w = t[1] == 'o' ? 8 : 4;  // co64 vs stco
      uint64_t count = be(b + 4, 4);
      if (8 + count * w > bl) { out.bad = true; return; }
      for (uint64_t i = 0; i < count; ++i) {
        uint64_t off = be(b + 8 + i * w, w);
        out.maxChunkOffset = std::max(out.maxChunkOffset, off);
        out.minChunkOffset = std::min(out.minChunkOffset, off);
      }
    }
    pos += len;
  }
}

bool verifyIsoBmff(File& f, uint64_t size, std::string& why) {
  bool ftyp = false, moov = false, mdat = false;
  uint64_t moovPos = 0, moovLen = 0, mdatData = 0, mdatEnd = 0;
  uint64_t pos = 0;
  while (pos < size) {
    uint8_t h[16];
    if (!f.seek(pos) || !f.read(h, 8)) { why = "cut off inside a box header"; return false; }
    uint64_t len = be(h, 4);
    uint64_t hdr = 8;
    if (len == 1) {  // 64-bit "largesize"
      if (!f.read(h + 8, 8)) { why = "cut off inside a box header"; return false; }
      len = be(h + 8, 8);
      hdr = 16;
    } else if (len == 0) {
      len = size - pos;  // box runs to end of file
    }
    if (len < hdr || len > size - pos) { why = "a box runs past the end of the file (truncated)"; return false; }
    if (!std::memcmp(h + 4, "ftyp", 4)) ftyp = true;
    if (!std::memcmp(h + 4, "moov", 4)) { moov = true; moovPos = pos + hdr; moovLen = len - hdr; }
    if (!std::memcmp(h + 4, "mdat", 4)) { mdat = true; mdatData = pos + hdr; mdatEnd = pos + len; }
    pos += len;
  }
  if (!ftyp) { why = "no ftyp box"; return false; }
  if (!moov) { why = "no moov index (the muxer did not finish)"; return false; }
  if (!mdat) { why = "no media data"; return false; }

  if (moovLen > (64ull << 20)) { why = "index is implausibly large"; return false; }
  std::vector<uint8_t> idx((size_t)moovLen);
  if (!f.seek(moovPos) || !f.read(idx.data(), idx.size())) { why = "index cannot be read"; return false; }
  IndexScan sc;
  scanBoxes(idx.data(), idx.size(), sc);
  if (sc.bad) { why = "index is malformed"; return false; }
  if (!sc.tables || !sc.sampleBytes) { why = "index lists no samples"; return false; }
  if (sc.minChunkOffset < mdatData || sc.maxChunkOffset >= mdatEnd) {
    why = "index points past the media data (truncated)";
    return false;
  }
  if (sc.sampleBytes > mdatEnd - mdatData) {
    why = "media data is shorter than the index says (truncated)";
    return false;
  }
  return true;
}

// EBML variable-length integer. Returns length in bytes (0 on error).
int readVint(File& f, uint64_t& value, bool& unknown, bool keepMarker) {
  uint8_t b0;
  if (!f.read(&b0, 1) || b0 == 0) return 0;
  int len = 1;
  while (!(b0 & (0x80 >> (len - 1)))) ++len;
  uint64_t v = keepMarker ? b0 : (b0 & (0xFF >> len));
  bool allOnes = (b0 & (0xFF >> len)) == (0xFF >> len);
  for (int i = 1; i < len; ++i) {
    uint8_t b;
    if (!f.read(&b, 1)) return 0;
    v = (v << 8) | b;
    if (b != 0xFF) allOnes = false;
  }
  value = v;
  unknown = allOnes;
  return len;
}

bool verifyMatroska(File& f, uint64_t size, std::string& why) {
  uint64_t id = 0, len = 0;
  bool unk = false;
  int n1 = readVint(f, id, unk, true);
  int n2 = n1 ? readVint(f, len, unk, false) : 0;
  if (!n1 || !n2 || id != 0x1A45DFA3) { why = "not a Matroska file"; return false; }
  uint64_t pos = n1 + n2 + len;  // skip EBML header
  if (!f.seek(pos)) { why = "cut off after the header"; return false; }
  n1 = readVint(f, id, unk, true);
  n2 = n1 ? readVint(f, len, unk, false) : 0;
  if (!n1 || !n2 || id != 0x18538067) { why = "no Segment"; return false; }
  if (unk) { why = "segment size never written (the muxer did not finish)"; return false; }
  if (pos + n1 + n2 + len != size) { why = "segment size does not match the file (truncated)"; return false; }
  return true;
}

std::string lowerExt(const std::string& p) {
  auto dot = p.find_last_of('.');
  std::string e = dot == std::string::npos ? "" : p.substr(dot + 1);
  for (auto& c : e) c = (char)tolower((unsigned char)c);
  return e;
}

} // namespace

bool fileExists(const std::string& p) {
  return GetFileAttributesW(widen(p).c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::string fileNameOf(const std::string& p) {
  auto s = p.find_last_of("/\\");
  return s == std::string::npos ? p : p.substr(s + 1);
}

bool verifyClip(const std::string& path, std::string& why) {
  uint64_t size = fileSize(path);
  if (size < 4096) { why = "file is missing or nearly empty"; return false; }
  File f(path);
  if (!f.f) { why = "file cannot be opened"; return false; }
  std::string ext = lowerExt(path);
  if (ext == "mp4" || ext == "mov") return verifyIsoBmff(f, size, why);
  if (ext == "mkv") return verifyMatroska(f, size, why);
  return true;  // unknown container: size check only
}

std::string moveUnique(const std::string& from, const std::string& toDir) {
  CreateDirectoryW(widen(toDir).c_str(), nullptr);
  std::string name = fileNameOf(from);
  auto dot = name.find_last_of('.');
  std::string stem = dot == std::string::npos ? name : name.substr(0, dot);
  std::string ext = dot == std::string::npos ? "" : name.substr(dot);
  for (int i = 1; i < 1000; ++i) {
    std::string to = toDir + "/" + stem + (i == 1 ? "" : " (" + std::to_string(i) + ")") + ext;
    // No REPLACE_EXISTING: never overwrite another clip.
    if (MoveFileExW(widen(from).c_str(), widen(to).c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
      return to;
    if (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS) return "";
  }
  return "";
}
