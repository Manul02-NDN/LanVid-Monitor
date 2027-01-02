# LanVid Monitor `v6.5.1` — 9-Камерний Студійний Мультив'юер та Віртуальні Камери `LanVid Cam 1..9`

[![Suite Release](https://img.shields.io/badge/LanVid_Suite-v6.5.1-0A84FF?style=flat-square&logo=github)](https://github.com/Manul02-NDN/lanvid/releases/latest)
[![Codec](https://img.shields.io/badge/ULLC_v12.2-Zero--Copy_D3D11%2FMetal-2EA043?style=flat-square)](https://github.com/Manul02-NDN/ullc-codec)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue?style=flat-square)](LICENSE)

> **English Summary:** **LanVid Monitor** (shipped in **LanVid & CrossLink Studio Suite v6.5.1**) is a cross-platform (`Windows x64`, `macOS arm64`, `Linux x86_64`) 9-camera broadcast multiviewer (`3×3`, `2×2`, `Solo 1×1`), remote optical camera controller, and 9-slot Windows DirectShow Virtual Camera bridge (`LanVidVirtualCam.dll` -> `LanVid Cam 1..9`) built over `ULLC v12.2` Zero-Copy GPU pipelines and `LVSP v1`, with full Ukrainian/English UI, UTF-16 Cyrillic path support, and `SSE4.2+` hardware compatibility.

**LanVid Monitor** — нативний кросплатформний 9-камерний мультив'юер режисера, контролер дистанційної оптики камер та міст віртуальних камер ОС (`LanVid Cam 1..9`) зі складу **[LanVid & CrossLink Studio Suite v6.5.1](https://github.com/Manul02-NDN/lanvid/releases/latest)**.

---

## Завантаження готових інсталяторів (`Suite v6.5.1`)

- **Windows x64 (`SSE4.2+` / `AVX2`):** **[`LanVid-Suite-Windows-x64-Setup.exe`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/LanVid-Suite-Windows-x64-Setup.exe)** (`LanVidMonitor.exe`, `LanVidVirtualCam.dll`, `lanvid_monitor_cli.exe`)
- **macOS (`Apple Silicon arm64`):** **[`LanVid-Suite-macOS.pkg`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/LanVid-Suite-macOS.pkg)** · **[`LanVid-Suite-macOS.dmg`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/LanVid-Suite-macOS.dmg)**
- **Linux (`x86_64`):** **[`lanvid-suite_amd64.deb`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/lanvid-suite_amd64.deb)** · **[`LanVid-Suite-Linux-x86_64.run`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/LanVid-Suite-Linux-x86_64.run)**

---

## Ключові можливості

- **Одночасний прийом до 9 живих камер (`Сітка 3×3`, `2×2`, `Solo 1×1`):** підтримка потоків `ULLC v12.2` (Zero-Copy `D3D11 / Metal / Vulkan`) та `LVSP v1` без переривання фонових слотів `1..9`, із рамками 3-станового `Tally` (`ON AIR` / `PVW` / `STBY`), поканальними VU-метрами звуку, індикацією заряду й температури смартфонів та повноекранним режимом `Clean Feed`.
- **9 незалежних віртуальних камер Windows DirectShow (`LanVid Cam 1..9`):** вмикання `[VCAM]` на будь-якій плитці реєструє віртуальну камеру без запитів UAC (`HKCU`), доступну в OBS Studio, vMix, Zoom, Teams і браузерах (`NV12 / YUY2 / RGB32`).
- **Меню `Файли ▾`, знімки кадрів та діагностика `.lvdiag`:** швидке збереження знімків екрана, експорт бортового журналу `.lvdiag` і повна підтримка кириличних `UTF-16` шляхів (`lanvid::fs`) та розширеної української типографіки без пропущених гліфів.
- **Дистанційне керування камерами та підключення за QR-кодом:** керування фокусом, експозицією, балансом білого й зумом мобільних камер `LanVid Camera` просто з плитки мультив'юера.

---

## Збірка з вихідного коду

```powershell
cmake -S . -B build-win64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DLVM_BUILD_UI=ON
cmake --build build-win64 --config Release --parallel
ctest --test-dir build-win64 --output-on-failure
```

## Ліцензія
100% **[MIT License](LICENSE)**.
