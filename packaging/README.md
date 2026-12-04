# Packaging

| Path | What |
|---|---|
| `cz.idaddy.TuxRGB.desktop`, `cz.idaddy.TuxRGB.metainfo.xml`, `cz.idaddy.TuxRGB.service.in` | Desktop entry, AppStream metadata, D-Bus activation; installed by `cmake --install` |
| `flatpak/cz.idaddy.TuxRGB.yml` | Flatpak manifest (KDE runtime) |
| `appimage/build-appimage.sh` | AppImage build with linuxdeploy + linuxdeploy-plugin-qt |
| `aur/PKGBUILD`, `aur/tuxrgb-git/PKGBUILD` | Arch User Repository: release and git packages |
| `../.github/workflows/build.yml` | CI: Arch build, AppImage and Flatpak bundle (artifacts on tags) |

All commands below run from the repository root.

## Check the metadata

    desktop-file-validate packaging/cz.idaddy.TuxRGB.desktop
    appstreamcli validate --no-net packaging/cz.idaddy.TuxRGB.metainfo.xml

## Flatpak

Needs `flatpak-builder` and the Flathub remote. The first build downloads the KDE SDK.

    flatpak-builder --user --install-deps-from=flathub --force-clean \
        --repo=flatpak-repo flatpak-build packaging/flatpak/cz.idaddy.TuxRGB.yml
    flatpak build-bundle --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
        flatpak-repo TuxRGB-x86_64.flatpak cz.idaddy.TuxRGB
    flatpak install --user TuxRGB-x86_64.flatpak

Or install straight from the build: add `--install` to the `flatpak-builder` line.
In the sandbox, start at login goes through the Background portal, and the firewall hint in
Settings is not shown (the sandbox cannot see the host's firewall). The command line works
as `flatpak run cz.idaddy.TuxRGB sync start` and so on.

The manifest builds the checkout it lives in. For Flathub, replace the `dir` source with the
`git` source shown in the manifest (tag plus commit hash).

## AppImage

Needs everything the normal build needs plus `curl`. The script downloads linuxdeploy and
linuxdeploy-plugin-qt (continuous builds) into `build-appimage/tools` the first time; set
`LINUXDEPLOY` and `LINUXDEPLOY_PLUGIN_QT` to use copies you already have.

    packaging/appimage/build-appimage.sh                # -> build-appimage/TuxRGB-x86_64.AppImage
    packaging/appimage/build-appimage.sh --appdir-only  # stage build-appimage/AppDir only, no downloads

The AppImage bundles Qt (Wayland, X11 and offscreen), the QML modules and the TLS plugins.
PipeWire is not bundled: the app uses the system's libpipewire, which every desktop with
screen sharing has. It needs the glibc of the build system or newer, so build it on the
oldest distribution you want to support. With `rsvg-convert` installed the AppImage also gets
a PNG icon for file managers.

## AUR

Build without installing:

    cd packaging/aur/tuxrgb-git && makepkg -f && namcap PKGBUILD *.pkg.tar.zst

To test unpushed commits, point the source at the local repository in a copy of the PKGBUILD:
`source=("tuxrgb::git+file:///path/to/tuxrgb#branch=<branch>")`.

After changing a PKGBUILD, refresh its `.SRCINFO`:

    makepkg --printsrcinfo > .SRCINFO

The AUR packages live in their own git repositories (`ssh://aur@aur.archlinux.org/tuxrgb.git`
and `.../tuxrgb-git.git`); copy `PKGBUILD` and `.SRCINFO` there, commit and push.

## Releasing

1. Set the version in `CMakeLists.txt` (`project(tuxrgb VERSION x.y.z)`) and add a
   `<release version="x.y.z" date="YYYY-MM-DD">` entry at the top of `<releases>` in the
   metainfo.
2. Commit, tag `vx.y.z`, push the tag. CI builds the AppImage and the Flatpak bundle and
   keeps them as workflow artifacts; attach them to a GitHub release.
3. AUR `tuxrgb`: set `pkgver=x.y.z`, `pkgrel=1`, run `updpkgsums` (replaces the `SKIP`
   checksum with the tag tarball's), `makepkg -f`, `makepkg --printsrcinfo > .SRCINFO`, then
   push to the AUR repository. `tuxrgb-git` needs no change for a release.
4. Flathub: update the `tag` and `commit` of the git source in the Flathub copy of the manifest.
