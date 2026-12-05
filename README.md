# Aurex

A Bee Swarm Simulator macro for Windows, macOS, and Linux X11. Still being worked on, so bug reports and recordings help a lot.

## Install

Download the package for your computer from [Releases](https://github.com/fenixJK/Renova/releases). Extract ZIPs into a folder you can write to.

- **Windows:** open `Aurex.exe`. Its third-party libraries are compiled in; no DLL folder is needed.
- **Mac:** open `Aurex.app`. Its third-party libraries are compiled in too; the app bundle holds the executable, icon and license notices. Allow Screen Recording and Accessibility in System Settings, then reopen it. Requires macOS 14 or newer.

- **Linux preview:** sign into an **X11** session on an x86-64 desktop. With Flathub configured, install the downloaded bundle with `flatpak install --user --bundle ./Aurex-0.5.2-Linux-x64.flatpak`. Open Bee Swarm in [Sober](https://vinegarhq.org/Sober/Installation.html) in desktop mode before starting Aurex. Debian 13 users can also build a `.deb` using the instructions below.

On Windows and macOS, settings are saved in `AurexData` beside the app. On Linux, they live under the app's XDG data directory (`~/.local/share/Aurex/Aurex` for a native install). Keep that data when updating. It can contain your Discord credentials, so don't share it.

The app also creates its Lua paths and patterns there on first launch, ready to edit.

On Windows and macOS, Aurex checks for a newer release when it opens. Choose **Update and restart**, or use the version number at the bottom of the sidebar to check later. Stop the macro before installing an update. The updater replaces the app and keeps `AurexData`; on Mac, you may need to refresh Screen Recording and Accessibility permissions after replacement.

Beta releases are also offered, clearly marked **Beta**, with a separate **Install beta and restart** button. Choose **Later** to keep your current version. A final release replaces its beta when it becomes available.

## Build it yourself

Download the source and open a terminal in its folder. On Mac and Windows, the build scripts compile the required libraries and put the app and a ZIP in `dist/`. The first build takes longer, and later builds reuse the compiled libraries.

### Mac

Install the [Xcode Command Line Tools](https://developer.apple.com/xcode/resources/) and [Homebrew](https://brew.sh), then run:

```sh
brew install cmake ninja
bash build.sh
```

Build on Apple Silicon for Apple Silicon, or on an Intel Mac for Intel.

### Windows

Install Visual Studio 2022's **Desktop development with C++** workload, including **C++ CMake tools for Windows**, and [Git](https://git-scm.com/downloads/win).

Open PowerShell in the source folder and run:

```powershell
.\build.cmd
```

This builds for Windows x64 and sets up the compiler automatically. The ZIP contains the EXE, `LICENSE` and `THIRD_PARTY_NOTICES.txt`.

### Linux

For the cross-distribution x86-64 package, install Flatpak and Flatpak Builder,
then configure the Flathub remote and run from the source checkout.

```sh
flatpak remote-add --user --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
bash packaging/linux/build-flatpak.sh
```

For a native Debian 13 build, install the development packages and build a DEB.

```sh
sudo apt install build-essential file cmake ninja-build pkg-config qt6-base-dev qt6-websockets-dev \
    libopencv-dev libxcb1-dev libxcb-xtest0-dev libxcb-keysyms1-dev libtesseract-dev
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DHIVE_RELEASE_LTO=OFF
cmake --build build-linux --parallel
cpack --config build-linux/CPackConfig.cmake -B dist
```

Install the resulting package with `sudo apt install ./dist/aurex_0.5.2_amd64.deb`.
The package pulls in English text recognition data and FFmpeg.

For a beta build, add `-DAUREX_VERSION_SUFFIX=-beta.1` to the build command and publish it with the matching tag (for example, `v0.3.0-beta.1`) marked as a prerelease. Omit the suffix for a stable build.

Licensed under [GPL-3.0](LICENSE).
