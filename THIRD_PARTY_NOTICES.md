# Third-Party Notices

**AeroGrid-FPV** is licensed under the **GNU General Public License v2.0 only (`GPL-2.0-only`)** — see [LICENSE](LICENSE).

It builds upon, includes, or distributes the following open-source projects and components under their respective licenses.

---

## 1. Upstream & Core Projects (`GPL-2.0-only`)

- **[nkozawa/fpv-display](https://github.com/nkozawa/fpv-display)** — upstream native SDL3 desktop FPV receiver framework (`GPL-2.0-only`). Full upstream git history is preserved in this repository.
- **[gilankpam/kepyur](https://github.com/gilankpam/kepyur)** (`third_party/kepyur`) — analog NTSC/PAL and HDZero DSP/radio engine (`GPL-2.0-only`). See `third_party/kepyur/LICENSE` and `third_party/kepyur/THIRD_PARTY_NOTICES.md`.
- **[snokvist/wifi-sdr](https://github.com/snokvist/wifi-sdr)** (`third_party/kepyur/third_party/wifi-sdr`) — RTL88xx raw-IQ streaming stack and on-chip MIPS16e2 streamer firmware.
- **[OpenIPC/devourer](https://github.com/OpenIPC/devourer)** (`third_party/kepyur/third_party/wifi-sdr/external/devourer`) — Realtek Jaguar2/3 USB HAL (`GPL-2.0-only`). See `third_party/kepyur/third_party/wifi-sdr/external/devourer/LICENSE`.
- **[Auburn/fpvDROID](https://github.com/Auburn/fpvDROID)** — RTL8822B on-chip C2H RX-DMA unwedge recovery mechanism (`src/wsdr_unwedge/`).
- **[scerstt/PlayRX](https://github.com/scerstt/PlayRX)** — reference for the Windows WinUSB `RAW_IO` pipe-policy patch in `scripts/apply_patches.py` and direct strip-by-strip texture update behavior noted in `src/receiver_slot.cpp`.

---

## 2. HDZero Betaflight OSD Font (`MIT License`)

`assets/osd/BTFL_000.bmp` (bundled in releases as `osd/BTFL_000.bmp`) is the Betaflight OSD font copied from [hd-zero/hdzero-goggle](https://github.com/hd-zero/hdzero-goggle) (`mkapp/app/resource/OSD/FC/BTFL_000.bmp`) via `kepyur`.

```text
MIT License

Copyright (c) 2022 The HDZero Goggle Project

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

---

## 3. SDL3 (`zlib License`)

The Windows portable release bundles `SDL3.dll` (version **3.2.10**), dynamically linked at runtime. Source: https://github.com/libsdl-org/SDL

```text
Copyright (C) 1997-2025 Sam Lantinga <slouken@libsdl.org>

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
```

---

## 4. zlib (`zlib License`)

Source included in `deps/zlib/zlib-1.3.1/` and statically linked on Windows.

```text
Copyright notice:

 (C) 1995-2022 Jean-loup Gailly and Mark Adler

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.

  Jean-loup Gailly        Mark Adler
  jloup@gzip.org          madler@alumni.caltech.edu
```

---

## 5. libusb (`LGPL-2.1`)

`deps/libusb-src/libusb-1.0.29/` is statically linked into `fpv-quadrx.exe` on Windows with build-time patches for WinUSB `RAW_IO` and batched IOCP completion (`GetQueuedCompletionStatusEx` + `THREAD_PRIORITY_TIME_CRITICAL` + MMCSS `Pro Audio`).

- License: **GNU Lesser General Public License v2.1** — see `deps/libusb-src/libusb-1.0.29/COPYING`.
- Full source code and the applied patches (`scripts/apply_patches.py`) are published in this repository under GPL-2.0-only, satisfying LGPL-2.1 redistribution terms.
- Upstream project: https://github.com/libusb/libusb

---

## 6. stb (`Public Domain / MIT`)

`deps/stb/stb_truetype.h` (v1.28) by Sean Barrett / RAD Game Tools is dual-licensed as **Public Domain (Unlicense)** or **MIT License** at your option. The full original license text is preserved inside `deps/stb/stb_truetype.h`.

---

## 7. FFmpeg (`GPL-3.0`, Aggregate External Executable)

The Windows portable release (`AeroGrid-FPV-win64.zip`) bundles **`ffmpeg.exe`** solely as a **separate external executable** invoked via subprocess pipe for optional MP4 DVR recording. It is **not linked** into `fpv-quadrx.exe` (separate program aggregation).

- **Build**: `ffmpeg version 9.1-essentials_build-www.gyan.dev` (compiled with `--enable-gpl --enable-version3 --enable-static`).
- **License**: **GNU General Public License v3.0 (`GPL-3.0`)** — included in the Windows release archive as `ffmpeg-LICENSE.txt`.
- **Corresponding Source & Build Info**:
  - Official FFmpeg source releases: https://ffmpeg.org/download.html
  - Official FFmpeg Git repository: https://git.ffmpeg.org/ffmpeg.git
  - Gyan.dev Windows build scripts, dependencies, and release archive info: https://www.gyan.dev/ffmpeg/builds/

The macOS Apple Silicon release (`AeroGrid-FPV-macOS-arm64.zip`) likewise bundles Homebrew's `ffmpeg` binary (and its relocated shared libraries under `Contents/Frameworks/`) solely as a separate external executable for optional DVR recording; upstream FFmpeg source is available at https://ffmpeg.org/download.html and Homebrew formula metadata at https://formulae.brew.sh/formula/ffmpeg.

If you build AeroGrid-FPV from source yourself, FFmpeg is optional and only required for MP4 DVR recording.

---

## Trademarks Notice

References to **HDZero**, **Betaflight**, **Realtek**, **TP-Link**, **Windows**, and **macOS** are used solely to identify hardware, protocol, or platform compatibility. All trademarks remain the property of their respective owners.
