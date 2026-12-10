# CLAUDE.md

Guidance for Claude Code sessions in this repository. Keep it short and current.

## Where things are

- `docs/PROJECT_PLAN.md`: goals, architecture, milestones (status of each), open decisions.
  **Read it at the start of a session.**
- `docs/adr/NNNN-*.md`: why each decision was made. Accepted ADRs are not rewritten; a change
  gets a new ADR or a dated amendment (ADR-0001).
- `README.md`: build instructions, CLI usage, project status.

## How we work

Design first, then code (PROJECT_PLAN section 0): discuss options → the user decides → record
an ADR → implement on a branch → explain → the user reviews locally → commit and merge.
Never write feature code before its design is agreed.

Git:
- One branch per milestone (`m3-cli`, `m3b-category-groups`). Commit the ADR / plan update
  first; leave the implementation **uncommitted** until the user has reviewed it.
- No GitHub pull requests. When the user says "commit and push": one commit, then
  `git merge --ff-only` into `master`, push, and delete the branch.
- Before rewriting the plan or other docs, commit the previous version first.
- PowerShell 5.1 breaks quoted multi-line messages: write the message to a file and use
  `git commit -F <file>`.

## Architecture rules

- `src/core`: domain logic, **pure C++23, no Qt, no I/O**. Repository interfaces live here.
- `src/storage`: SQLite behind the core interfaces, pure C++23. `sqlite3.h` is included only
  in `storage/sqlite/*.cpp`.
- `src/cli`: `mymoney_cli_lib` (commands return text) + `main.cpp` (the only place that prints).
- `src/ui`, `src/app`: the Qt Quick app, the only code that uses Qt.
- Targets are added in this order in the top-level `CMakeLists.txt`: the pure C++ part before
  `qt_standard_project_setup()`, so AUTOMOC never touches it.

## Conventions

- Google C++ style (ADR-0008) with `.cpp`/`.h` files (ADR-0011). Includes are written from
  `src/` (`#include "core/money.h"`); header guards `MYMONEY_<PATH>_<FILE>_H_`.
- No exceptions: errors are `core::Result<T>` / `core::Status` (`std::expected`). Broken
  invariants: `core::Check()` (active in Release too).
- Money is `int64` minor units + currency, never floating point.
- Every business rule has a test. Repository behaviour is covered by the **contract tests**
  (`tests/storage/repository_contract_test.cpp`), which run against both the in-memory fakes
  (`tests/core/fakes/`) and SQLite. The fakes must mirror the database constraints.
- New schema changes: a new numbered file in `src/storage/migrations/`, registered in
  `src/storage/CMakeLists.txt`. Never edit a migration that has been committed.
- **clang-tidy must report 0 findings** (findings are errors). Suppress only with
  `NOLINT(<check>)` plus the reason in a comment. Run clang-format on every changed file.

## Build and test

Windows tools: Qt 6.12.1 in `C:\Qt`, Qt Creator 21, VS 2026 (MSVC), Qt's CMake 3.30 and Ninja
in `C:\Qt\Tools`. The paths below are these tools' default install locations; check them on a
new machine. Command-line builds need the MSVC environment:

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
set PATH=C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\Ninja;%PATH%
cmake --preset windows-noui-debug && cmake --build --preset windows-noui-debug && ctest --preset windows-noui-debug
```

- `windows-noui-debug`: core, storage, CLI and all tests, without Qt (fastest check).
- `local-windows-debug` / `local-windows-release`: with Qt; defined in the git-ignored
  `CMakeUserPresets.json` (Qt path). `--target install` creates a runnable `dist/<preset>/`.
- From the PowerShell tool: first prepend Qt's CMake and Ninja and
  `C:\Program Files (x86)\Microsoft Visual Studio\Installer` to `$env:PATH` in PowerShell,
  then run `cmd /c "call ...vcvarsall.bat x64 && cmake ... && ..."`. Without the Installer
  folder `vcvarsall.bat` cannot find `vswhere.exe`. Do not put `set PATH=...;%PATH%` inside
  that one line: cmd expands `%PATH%` when it reads the line, before vcvarsall runs, so MSVC
  drops out of `PATH` and CMake finds no compiler. A failed configure caches the broken
  compiler setup (e.g. no `/EHsc`) - fix that with `cmake --preset <name> --fresh`.

**Linux** (WSL distro `Ubuntu-26.04`, GCC 15, CMake 4.2):
from the repository root in PowerShell,
`wsl -d Ubuntu-26.04 --cd "$PWD" -- bash -lc "cmake --preset linux-noui-debug && cmake --build --preset linux-noui-debug && ctest --preset linux-noui-debug"`
(`--cd` needs an absolute Windows path; WSL maps it to `/mnt/c/...`).
Start `wsl` with a timeout (`Start-Process ... WaitForExit`): a distro waiting for input
blocks every command.

**Android** builds normally run in Qt Creator (kits `Qt 6.12.1 for Android arm64-v8a` for
the Pixel 6, `x86_64` for the emulator AVDs `Emulator_Pixel6` (3-button navigation) and
`Emulator_Pixel6_Gestures` (gesture navigation, like the phone)). From the terminal, reuse Qt Creator's
build folder; it uses the NMake/JOM generator:

```bat
set PATH=C:\Qt\Tools\QtCreator\bin\jom;C:\Qt\Tools\CMake_64\bin;%PATH%
cmake -S . -B build\Qt_6_12_1_for_Android_arm64_v8a_Debug
cmake --build build\Qt_6_12_1_for_Android_arm64_v8a_Debug --target mymoney_app
cmake --build build\Qt_6_12_1_for_Android_arm64_v8a_Debug --target apk
```

If the folder does not exist yet (Qt Creator has not built that kit), create it the way Qt
Creator would, so it can take the folder over later. For the emulator use `android_x86_64` and
`..._x86_64_Debug`:

```bat
set JAVA_HOME=C:\Program Files\Eclipse Adoptium\jdk-17.0.21.10002-hotspot
set ANDROID_SDK_ROOT=%LOCALAPPDATA%\Android\Sdk
C:\Qt\6.12.1\android_arm64_v8a\bin\qt-cmake.bat -S . -B build\Qt_6_12_1_for_Android_arm64_v8a_Debug ^
  -G "NMake Makefiles JOM" -DCMAKE_BUILD_TYPE=Debug -DQT_USE_TARGET_ANDROID_BUILD_DIR:BOOL=ON ^
  -DQT_HOST_PATH=C:/Qt/6.12.1/msvc2022_64 -DANDROID_SDK_ROOT=%ANDROID_SDK_ROOT% ^
  -DANDROID_NDK_ROOT=%ANDROID_SDK_ROOT%\ndk\30.0.16248370 -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
```

Without `QT_USE_TARGET_ANDROID_BUILD_DIR` (Qt Creator always passes it) the APK goes to
`src\app\android-build\` instead of the path below, and the back test does not find it.

`mymoney_app` builds only the native library; the `apk` target packages it
(`src\app\android-build-mymoney_app\mymoney_app.apk`). Gradle leaves a daemon running that
keeps output pipes open: do not wait on piped Gradle output; check for the `.apk` file instead.
The daemon also keeps a redirected log file open: give every build a new log file name, and
always compare the `.apk` timestamp - an old log can look like a successful build.

**Android back-navigation smoke test** (ADR-0019 amendment): start an emulator
(`emulator -avd <name>` via `Start-Process`, not `cmd /c start`; after an emulator was killed,
add `-no-snapshot-load` once), build the APK for its ABI, then
`powershell -ExecutionPolicy Bypass -File tools\android-back-test.ps1 -Device emulator-5554`.
It installs with `install -r` (data kept), prints PASS/FAIL per check, exits 1 on a failure and
leaves screenshots in `build\android-back-test\`. Run it on both emulators after changes to
navigation, dialogs or `Main.qml`; a single run can hide a timing bug, so repeat it.
On emulators it also taps Save to reach the "Save anyway?" dialog (ADR-0021); that check needs
a pre-filled account that warns below zero and an expense category, else it prints SKIP. The
emulators' data was seeded with the CLI for this (`Card`, `Credit card`, `Cash USD`,
`Food › Groceries`): build a database with `mymoney-cli --db`, `adb push` it to
`/data/local/tmp`, then (app stopped) `adb shell run-as io.github.romantsovs.mymoney cp
/data/local/tmp/<file> files/mymoney.sqlite`.

**Static analysis** with Visual Studio's LLVM 22, using the compile commands of a build folder.
No version is pinned yet; the CI (when it comes) will decide. Qt Creator 21 ships LLVM 23,
which reports more (e.g. `readability-trailing-comma`); keep new code clean under it too.

```bat
set LLVM=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin
"%LLVM%\clang-tidy.exe" -p build\windows-noui-debug --quiet <file.cpp>
"%LLVM%\clang-format.exe" -i <files>
cmake --build --preset local-windows-debug --target mymoney_ui_qmllint
```

UI files need a Qt build folder for clang-tidy (`-p build\windows-debug`). qmllint must
report 0 warnings too (ADR-0016).

## Gotchas

- PowerShell treats `12,50` as an array: quote such amounts (`"12,50"`) when running the CLI.
  Quote people too (`'@Anna'`): an unquoted `@Anna` is splatting and passes nothing.
- `mymoney-cli.exe` uses a UTF-8 manifest; `[Console]::OutputEncoding = [Text.Encoding]::UTF8`
  makes PowerShell show its Cyrillic output correctly.
- Line endings are LF everywhere (`.gitattributes`).
- Android back (gesture or button) arrives as `Qt.Key_Back` at the focused item. In Qt 6.12 a
  back key that no item accepts moves the app to the background — `ApplicationWindow.onClosing`
  never runs. Back is handled in `Main.qml` (`Keys.onBackPressed`); controls outside the pages
  must not take focus (`focusPolicy: Qt.NoFocus`), and every `Dialog`/`Popup`/`Menu` needs
  `focus: true` and `closePolicy: Popup.CloseOnEscape | Popup.CloseOnReleaseOutside` (the edge
  gesture's first touch would close it on *press* outside, and back would then act twice).
  Qt sometimes reports a handled back press as unaccepted (a race), so the back *release* is
  accepted too, and the focus never stays on the window's root item (`Main.qml`).
- Android draws the app edge to edge: controls outside the window's content (the footer tab
  bar) must take `SafeArea.margins` as padding themselves.
- Android pans the window once, when the keyboard opens, just far enough to show the focused
  field; it does not follow the field afterwards, and the page does not scroll. Anything below
  the field stays hidden, and a row that appears above it while typing pushes it under the
  keyboard. The label field in `OperationForm.qml` scrolls the form by its own moves.
- Android's font (Roboto) has no dingbats: `✕` and `✎` show as empty boxes there, though the
  desktop shows them. Use `×` or a word; `‹ › ⋮ ≈ ⇄ → · …` are fine. Check new symbols on
  the emulator.
