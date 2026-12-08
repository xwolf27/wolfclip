#pragma once
// Structural check of a finished clip file, without decoding anything.
//   MP4/MOV: the top-level boxes must chain exactly to the end of the file and
//            include ftyp, moov (the index) and mdat (the media).
//   MKV:     EBML header, then a Segment whose stored size ends exactly at the
//            end of the file (ffmpeg writes that size only when it finishes).
// A clip that passes is complete and was finalised by the muxer.
#include <string>

bool verifyClip(const std::string& path, std::string& why);

// Moves a file, creating the target folder. If the name is taken, appends
// " (2)", " (3)", ... Returns the final path, or "" on failure.
std::string moveUnique(const std::string& from, const std::string& toDir);

// "<dir>/name.ext" helpers.
std::string fileNameOf(const std::string& path);
bool fileExists(const std::string& path);
