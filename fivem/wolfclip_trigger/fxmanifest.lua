fx_version 'cerulean'
game 'gta5'
lua54 'yes'

name 'wolfclip_trigger'
description 'Asks the local WolfClip app to save a clip on kills, deaths or a command'
version '0.1.0'

client_scripts {
    'config.lua',
    'client.lua',
}

ui_page 'html/index.html'
files { 'html/index.html' }
