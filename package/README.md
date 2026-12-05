# package/

The launchers, as this repository ships them.

Four files differ from `TriadWars-Menu (1).zip`, all for one reason: the drop folder carries
its own Python in `python/`, so nothing has to be installed and nothing has to be on `PATH`.

| File | Change |
| --- | --- |
| `Play-TriadWars.bat` | runs `python\python.exe` (or `%TWP_PYTHON%`), passes it to `LocalServer\start.ps1 -Python`, and says which file is missing if `python\` did not come along |
| `Change-Look.bat` | the `where python` check is replaced by "is `python\python.exe` here"; the picker runs on it |
| `Restore-Original-Config.bat` | same |
| `Player-Model-Changer.bat` | opens the numbered outfit picker (`playermodel.py menu`) instead of `model_manager.py`, which is a Tk window - Tk is not in the embeddable Python, and adding it would be another 13 MB and 1100 files for the same choice |

`Play-TriadWars-FPS.bat` and `INSTRUCTIONS.txt` are taken unchanged from the zip (the FPS
launcher just calls `Play-TriadWars.bat`). `model_manager.py` is copied for anyone who does
have a full Python and wants the GUI.

```sh
camera/tools/build_package.sh      # -> dist/TriadWars-DragAndDrop (+ two zips)
```

See the repository [README](../README.md#the-drag-and-drop-folder) and the `SETUP.txt` the
build writes (the text is in `camera/tools/build_package.sh`).
