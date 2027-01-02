# Launcher pictures (iPhone and iPad)

Put three pictures of your own here, and they appear at the top of the
launcher's tabs, fading into black:

| file                                  | tab         |
| ------------------------------------- | ----------- |
| `game.jpg` (or `.png`)                | Game        |
| `multiplayer.jpg` (or `.png`)         | Multiplayer |
| `settings.jpg` (or `.png`)            | Settings    |

Tall or wide pictures both work; the picture fills the width of the screen.
Without a file a tab is plain black. The pictures are bundled into the app
when you build it (`./rebuild.sh --iphone --no-game`); this folder's contents
other than this note are not committed (see `.gitignore`), so that artwork
you do not own is never published.
