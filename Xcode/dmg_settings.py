# dmgbuild settings for the macOS disk image (https://dmgbuild.readthedocs.io)
#
#   dmgbuild -s Xcode/dmg_settings.py -D app=build/Release/GLMaze.app GLMaze GLMaze.dmg
#
# Shows GLMaze.app on the left and a link to /Applications on the right,
# on either side of the arrow in background.png (650 x 450).
# Run it from the repository root: the icon and background paths are relative to it.

import os.path

application = defines.get("app", "build/Release/GLMaze.app")  # noqa: F821 (provided by dmgbuild)
appname = os.path.basename(application)

format = "UDZO"
filesystem = "HFS+"
size = None

files = [application]
symlinks = {"Applications": "/Applications"}
hide_extensions = [appname]

icon = "Xcode/glmaze.icns"
background = "Xcode/background.png"

show_status_bar = False
show_tab_view = False
show_toolbar = False
show_pathbar = False
show_sidebar = False

# 650 x 450 content plus Finder's 28 pt title bar
window_rect = ((200, 120), (650, 478))
default_view = "icon-view"
arrange_by = None
icon_size = 128
text_size = 14
label_pos = "bottom"
icon_locations = {
    appname: (180, 200),
    "Applications": (485, 200),
}
