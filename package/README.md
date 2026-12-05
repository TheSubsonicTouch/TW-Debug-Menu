# package/

The launchers, as this repository ships them.

`Play-TriadWars.bat` is the shipped one plus a `where python` check before anything starts.
Without it, a PC without Python on `PATH` gets `start.ps1` writing its message into a window
that closes at once, and then a game that never loads. With it, the message is on screen
until a key is pressed. Nothing else in the file changed.

The rest - `Play-TriadWars-FPS.bat`, `Change-Look.bat`, `Player-Model-Changer.bat`,
`Restore-Original-Config.bat`, `model_manager.py`, `INSTRUCTIONS.txt` - is taken unchanged
from `TriadWars-Menu (1).zip` when the drop folder is built, so it is not duplicated here.

```sh
camera/tools/build_package.sh      # -> dist/TriadWars-DragAndDrop (+ .zip)
```

The folder that script produces is what goes next to `TriadWars.exe`; see
[`SETUP.txt`](../camera/tools/build_package.sh) (the text is in the script) and the
repository's [README](../README.md#the-drag-and-drop-folder).
