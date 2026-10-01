# dist/

This folder is the **payload** that `tools/deploy.py` copies into the game directory.

Nothing here is committed except this README. For the Phase 0 safety test, run:

```
python tools/deploy.py --prepare-test
```

That writes a harmless text file here. Later phases will copy compiled shaders, INI files, and injection DLLs into this folder before deploy.

`deploy.py` will refuse to copy `mgsvtpp.exe` or anything under `master/`.
