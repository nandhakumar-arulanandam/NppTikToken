# NppTikToken

A **Notepad++** plugin that shows **token counts** using OpenAI’s **[tiktoken](https://github.com/openai/tiktoken)** (same encodings as the API), in the **status bar**. Optionally it can **highlight each token** with cycling pastel colors (UTF-8 buffers only), in the spirit of the **[OpenAI tokenizer](https://platform.openai.com/tokenizer)** page.

## Author

**Nandha Kumar Arulanandam** — GitHub: [@nandhakumar-arulanandam](https://github.com/nandhakumar-arulanandam)

## Features

- **Status bar**: token count (and model) in the first status pane; Notepad++ keeps length/lines in the next pane.
- **Selection**: if text is selected, counts (and highlights, if enabled) apply **only to the selection**; otherwise the **whole document**.
- **Settings**: Python path, default model / encoding name, optional **highlight tokens** checkbox (off by default).
- **Number formatting**: comma grouping for smaller counts; compact **K / M / B** for larger values.

## Requirements

- **Notepad++** (64-bit recommended; match the plugin DLL architecture).
- **Python** with the same bitness as Notepad++, and **`tiktoken`**:

  ```bash
  python -m pip install -r requirements.txt
  ```

- Deploy **`python/tiktoken_count.py`** next to the DLL (see layout below).

## Install

1. Build the DLL (see **Build**), or use a prebuilt `NppTikToken.dll` if you have one.
2. Under your Notepad++ `plugins` folder, create:

   ```text
   plugins\NppTikToken\NppTikToken.dll
   plugins\NppTikToken\python\tiktoken_count.py
   ```

3. Restart Notepad++.
4. **Plugins → NppTikToken → Settings**: set **Python executable** and **model** (e.g. `gpt-4o`, `gpt-5`, or encoding name like `o200k_base`).

After code changes, you usually only need to copy the new **DLL**; copy **`python/tiktoken_count.py`** again when that script changes.

## Build

Prerequisites: **CMake**, **Visual Studio 2022** (Desktop development with C++), Windows SDK.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Use **`-A Win32`** if your Notepad++ is 32-bit. The built DLL is typically:

`build\Release\NppTikToken.dll`

## Project layout

| Item | Description |
|------|-------------|
| `src/` | C++ plugin sources |
| `include/` | Notepad++/Scintilla headers (vendored from upstream) |
| `python/tiktoken_count.py` | Tiktoken CLI used by the DLL |
| `NppTikToken.rc`, `resource.h` | Dialog resources |
| `CMakeLists.txt` | Build definition |
| `LICENSE`, `NOTICE` | Apache-2.0 license text and copyright / attribution |
| `.cursor/rules/` | Cursor agent context for this repo |

## Configuration file

Settings are stored in **`NppTikToken.ini`** (under the Notepad++ plugin config directory when available). Keys include **`PythonPath`**, **`Model`**, and **`HighlightTokens`**.

## Git

Initialize a repository if you have not already:

```bash
git init
git add .
git status
git commit -m "Initial commit: NppTikToken plugin"
```

`.gitignore` excludes `build/`, Visual Studio artifacts, and Python caches. `.gitattributes` sets sensible line endings.

## License

Copyright 2026 Nandha Kumar Arulanandam (https://github.com/nandhakumar-arulanandam). Original work in this repository (plugin sources, `python/tiktoken_count.py` as contributed here, `README.md`, build metadata, and Cursor rules) is licensed under the **Apache License, Version 2.0**. See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE).

SPDX-License-Identifier: Apache-2.0

## Third-party notices

Header files under `include/` are taken from the **[Notepad++](https://github.com/notepad-plus-plus/notepad-plus-plus)** project (see file headers for license/copyright). This plugin is separate from those projects; follow their terms when redistributing or modifying vendored headers.

## Links

- [Author on GitHub](https://github.com/nandhakumar-arulanandam)  
- [tiktoken](https://github.com/openai/tiktoken)  
- [Notepad++ plugin docs](https://npp-user-manual.org/docs/plugins/)  
