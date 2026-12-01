# Palantir

A live visual-jockey (VJ) engine: C++20 + OpenGL. Status: **M0 skeleton**. See [docs/README.md](docs/README.md) for research and the plan.

## Build (Windows, Visual Studio 2026 / MSVC)

```powershell
& "A:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -S . -B build
& "A:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" --build build --config Release
```

The first configure step downloads GLFW 3.4 and nlohmann/json 3.11.3 through FetchContent.

## Run

```powershell
.\build\Release\palantir.exe
```

| Option / key | Effect |
|---|---|
| `[dir]` | Folder of ISF `.fs` shaders (default: `shaders/` next to the exe) |
| `--monitor N` / `--fullscreen` | Pick the output display / start fullscreen |
| `--frames N --capture out.ppm` | Render N frames, save the last one, and exit (for tests) |
| ← / → | Previous / next shader |
| F · R · Esc | Toggle fullscreen · rescan shaders · quit |

Shaders hot-reload when you save them. M0 supports single-pass ISF generators with `float`, `bool`, `long`, `color`, `point2D`, and `event` inputs. Inputs use their `DEFAULT` values until the parameter system lands in M2.
