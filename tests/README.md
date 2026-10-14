# tests

Run with Python 3.11+ from the repo root:

```
python tests/test_deploy.py
```

`test_deploy.py` uses a fake game folder (an empty `mgsvtpp.exe` plus a temp `dist/`). It never touches a real MGSV install.


`python tests/film_preview.py [capture]` (ADR-0047) re-runs Fox's grade from `tools/rdc_find_post.py` dumps (checks it against the game's own output), then the film chain (Fox colour kept, film contrast, timing, halation, grain after AA) → `captures/results/film/` (`*_ab.png` half size, `*_crop.png` 1:1, `contact_sheet.png`, `chart.png` colour chart + tone curve).

`tests\emu\run_film_emu.bat` (ADR-0047): the plugin's C++ film model (`src/plugin/mgsvcs_film_model.h`) vs `tools/film_model.py` (65³ LUT + tables). `testsun_film_gpu_test.bat [capture ...]`: the game's film shader (grade copy, `MGSVCS_FILM = 1`) and `film_meter_cs.hlsl` on a GPU over `tools/rdc_find_post.py` dumps, compared with the Python reference; PNGs to `captures/results/film/*_gpu.png`.
