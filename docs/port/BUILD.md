# Building the port

The port is `port/` (CMake, C, SDL2), with the shared runtime in `runtime/` and Exhume in
`exhume/` (git submodules: `git submodule update --init`).

## Linux, or WSL

    sudo apt install build-essential cmake libsdl2-dev
    cmake -S port -B build/port -DCMAKE_BUILD_TYPE=Release
    cmake --build build/port -j

`rp.py` builds its own copy on WSL's file system (`~/seport-replay`): it builds much faster there
than on `/mnt/c`.

## Windows, with MSYS2's MinGW-w64

1. Install MSYS2's `mingw-w64-x86_64-gcc` and `mingw-w64-x86_64-SDL2`, and a CMake (MSYS2's, or
   Windows').
2. Build from PowerShell. TMP must name a folder gcc can write to: a shell that sets it to
   `C:\Windows` makes gcc fail with "Cannot create temporary file".

       $env:PATH = "C:\msys64\mingw64\bin;C:\msys64\usr\bin;" + $env:PATH
       cmake -S port -B build/win -G "MSYS Makefiles" -DCMAKE_BUILD_TYPE=Release `
             -DCMAKE_C_COMPILER=C:/msys64/mingw64/bin/gcc.exe -DCMAKE_MAKE_PROGRAM=C:/msys64/usr/bin/make.exe `
             -DSDL2_DIR=C:/msys64/mingw64/lib/cmake/SDL2
       make -C build/win -j8

3. Copy `C:\msys64\mingw64\bin\SDL2.dll` next to `build\win\se.exe`. It is the only DLL `se.exe`
   needs besides Windows' own.

A crash on Windows writes the exception, and the return addresses on the crashed stack as offsets
into `se.exe`, to `seport.log` in the home folder.

## Running

    se --data <the game folder> [--home <folder for settings and saved games>]

The game folder is remembered. It starts with `SAVAGE.EXE`, as DOS does (`se --help` lists the
options).

## Tests

Both builds pass the same checks:
- `rp.py port-chargen`;
- `rp.py savage-screens` for `_chargen`, `_menu` and `_ending`;
- `rp.py port` on each DOS recording.

For the Windows build, set `SE_PORT` to its `se.exe`, from Git Bash:

    SE_PORT="$(pwd -W)/build/win/se.exe" python tools/se/rp.py port-chargen build/win_chargen

(DOSBox-X's runs timed out when started from a PowerShell whose TMP named a scratch folder; from
Git Bash they did not.)
