# Installing Averunie

Averunie is a portable-first desktop application. It runs fully offline, needs
no account, and writes no configuration to the registry.

## Requirements

| Platform | Requirements |
|---|---|
| Windows | Windows 10 or 11, x64. The Microsoft Visual C++ Redistributable for Visual Studio 2015-2022 (x64) must be installed. |
| Linux | A 64-bit desktop distribution with glibc, X11 or Wayland, fontconfig, and the usual graphics libraries. Qt is bundled; only the system libraries are expected. |
| macOS | A current macOS release on Apple Silicon or Intel. The bundle is not signed or notarized in the current build. |

Optional engines are separate: Ghostscript for maximum PDF compression,
LibreOffice for layout-accurate Office conversion, and Tesseract language data
for OCR. See [where models and tools go](#where-models-and-external-tools-go).

## Windows portable package

The primary distribution is `Averunie-x64-portable.zip`.

1. Extract the ZIP to a folder you can write to, for example
   `C:\Tools\Averunie-x64-portable`.
2. Run `Averunie.exe`.
3. The folder contains `portable.flag`, so application data stays in `data\`,
   `cache\`, and `logs\` beside the executable. Nothing is installed and no
   administrator rights are needed.

The portable package also contains `AverunieWorker.exe`, `averunie-cli.exe`,
the Qt runtime and plugins, fonts, themes, licenses, and any bundled OCR model
packs. To move the application, move the whole folder.

## Windows installer

`Averunie-<version>-win64-setup.exe` is built with Inno Setup from the portable
package.

1. Run the installer.
2. It installs per user by default and does not require administrator rights.
   The privileges dialog can request elevation if you want a machine-wide
   install.
3. Start Averunie from the Start menu shortcut, or from the optional desktop
   shortcut.

An installed copy uses the per-user application data location, not the
installation directory, and does not use `portable.flag`.

## Linux

### Portable archive

`Averunie-<arch>-portable-linux.tar.gz`:

```bash
tar -xzf Averunie-*-portable-linux.tar.gz
cd Averunie-*-portable-linux
./Averunie.sh
```

`Averunie.sh` adds the bundled Qt libraries to `LD_LIBRARY_PATH` and starts the
application. The directory is portable in the same sense as the Windows
package: it contains `portable.flag`, so data stays beside the executable.

### Debian package

`averunie_<version>_<arch>.deb`:

```bash
sudo apt install ./averunie_1.0.0_amd64.deb
```

This installs the application under `/usr/lib/averunie`, a launcher at
`/usr/bin/averunie`, a desktop entry, and an icon. Remove it with:

```bash
sudo apt remove averunie
```

## macOS

Use `Averunie-<arch>-portable-macos.zip` or `Averunie-<version>-macos.dmg`.

1. Extract the ZIP or open the disk image.
2. Drag `Averunie.app` to Applications (or run it from the folder).
3. The bundle is unsigned, so Gatekeeper refuses the first launch.

### Gatekeeper note

For an unsigned build, use one of these:

- Right-click (or Control-click) `Averunie.app`, choose **Open**, and confirm.
- Open **System Settings > Privacy & Security**, scroll down, and choose
  **Open Anyway** after the first blocked attempt.
- From Terminal, remove the quarantine attribute:

  ```bash
  xattr -dr com.apple.quarantine /Applications/Averunie.app
  ```

Only do this for a copy you obtained from the official release and whose
checksum you verified.

## First launch

- On first start, Averunie creates its data, cache, log, and model directories if they do not exist, and opens (or creates) the SQLite database.
- The Home workspace appears with open actions, recent documents, collections,
  and entries to Batch processing and PDF tools.
- Nothing is downloaded, no account is requested, and no update check runs.
  OCR is unavailable until language data is present; PDF structure tools are
  unavailable if qpdf was not part of the build.

You can open a document from the Home page, the File menu, drag and drop, or by
passing a path on the command line:

```text
Averunie [--portable] [--data-dir <directory>] [document]
```

The headless interface is `averunie-cli` (see the top-level README for its
subcommands).

## Data locations

Application data is resolved by `AppPaths`:

| Mode | Data | Cache | Logs |
|---|---|---|---|
| Portable (`portable.flag` or `--portable`) | `<app dir>/data` | `<app dir>/cache` | `<app dir>/data/logs` |
| `--data-dir <dir>` | `<dir>` | `<dir>/cache` | `<dir>/logs` |
| Windows, per user | `%APPDATA%\Averunie\Averunie` (typically) | `%LOCALAPPDATA%\Averunie\Averunie` | `<data>/logs` |
| macOS, per user | `~/Library/Application Support/Averunie/Averunie` (typically) | `~/Library/Caches/Averunie/Averunie` | `<data>/logs` |
| Linux, per user | `~/.local/share/Averunie/Averunie` (typically) | `~/.cache/Averunie/Averunie` | `<data>/logs` |

The database is `averunie.db` in the data directory; the full-text index is a
separate `search-index.sqlite`. Documents are not copied into either one.
Temporary files live under the cache directory and are cleaned on shutdown and
swept at startup.

`--data-dir` wins over the portable marker for the data directory. If
`--portable` is also set, the cache and models still come from the application
directory.

## Where models and external tools go

**OCR language data (Tesseract).** Place `<language>.traineddata` files in the
`models/tesseract` directory (beside the executable in portable mode, under the
data directory otherwise), or import them from the Text recognition workspace.
The `TESSDATA_PREFIX` environment variable, when set, takes precedence. Language
data is never downloaded by Averunie.

**ONNX model packs.** A pack goes under `models/onnx/<pack name>` (the shipped
package includes `models/onnx/default`). Each pack needs its own license review;
see `models/onnx/README.md`.

**Ghostscript and LibreOffice.** These are never bundled. Install them yourself
and set their executable paths in **Settings > Integrations**. Ghostscript
enables maximum PDF compression; LibreOffice enables layout-accurate Office to
PDF conversion. Without them, the corresponding controls explain what is
missing.

## Uninstalling

| Package | What to do | What is left behind |
|---|---|---|
| Windows portable | Delete the extracted folder. | Nothing outside the folder, unless you used `--data-dir`. |
| Windows installer | **Settings > Apps > Installed apps > Averunie > Uninstall**, or the Start menu uninstall shortcut. | Per-user data in `%APPDATA%` (and cache in `%LOCALAPPDATA%`) is not removed; delete it manually if you want a clean removal. |
| Linux portable | Delete the extracted folder. | Nothing outside the folder, unless you used `--data-dir`. |
| Linux `.deb` | `sudo apt remove averunie` | User data in `~/.local/share` and `~/.cache` remains. |
| macOS | Move `Averunie.app` to the Trash. | User data in `~/Library/Application Support` and `~/Library/Caches` remains. |

To start fresh without uninstalling, use **Settings > Backup / Restore / Reset**
(the Reset button restores preference defaults) or close the application and
delete the data directory listed above. Deleting the data directory also removes
recent documents, bookmarks, collections, saved sessions, and the search index;
your documents themselves are untouched.
