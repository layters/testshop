#!/usr/bin/env bash
# Run in a clean Ubuntu 22.04 checkout with the dependencies from linux.yml.
set -euo pipefail
cd "$(dirname "$0")/../.."
arch=$(uname -m)
mkdir -p build/pb
work=$(mktemp -d "$PWD/build/appimage.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
app=$work/AppDir
usr=$app/usr

# Use versioned releases. Upstream replaces its continuous builds.
fetch() {
    local repo=$1 tag=$2 name=$3 sha=$4 file=$3-$arch.AppImage
    [[ $name == runtime ]] && file=runtime-$arch
    curl -fsSL --retry 3 --max-time 180 "https://github.com/$repo/releases/download/$tag/$file" -o "$work/$name"
    echo "$sha  $work/$name" | sha256sum -c -
    chmod +x "$work/$name"
}

case "$arch" in
    x86_64)
        cpu=default
        fetch linuxdeploy/linuxdeploy 1-alpha-20251107-1 linuxdeploy c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d
        fetch linuxdeploy/linuxdeploy-plugin-qt 1-alpha-20250213-1 linuxdeploy-plugin-qt 15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724
        fetch AppImage/appimagetool 1.9.1 appimagetool ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
        fetch AppImage/type2-runtime 20251108 runtime 2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
        ;;
    aarch64)
        cpu=armv8-a
        fetch linuxdeploy/linuxdeploy 1-alpha-20251107-1 linuxdeploy 620095110d693282b8ebeb244a95b5e911cf8f65f76c88b4b47d16ae6346fcff
        fetch linuxdeploy/linuxdeploy-plugin-qt 1-alpha-20250213-1 linuxdeploy-plugin-qt bf1c24aff6d749b5cf423afad6f15abd4440f81dec1aab95706b25f6667cdcf1
        fetch AppImage/appimagetool 1.9.1 appimagetool f0837e7448a0c1e4e650a93bb3e85802546e60654ef287576f46c71c126a9158
        fetch AppImage/type2-runtime 20251108 runtime 00cbdfcf917cc6c0ff6d3347d59e0ca1f7f45a6df1a428a0d6d8a78664d87444
        ;;
    *) echo "Unsupported architecture: $arch" >&2; exit 1 ;;
esac

export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-2}
monero=external/monero-cpp/external/monero-project
cmake -S "$monero" -B "$monero/build/release" -DCMAKE_BUILD_TYPE=Release \
    -DARCH="$cpu" -DBUILD_SHARED_LIBS=OFF -DSTATIC=OFF -DBUILD_TESTS=OFF \
    -DMANUAL_SUBMODULES=ON -DSTACK_TRACE=OFF
cmake --build "$monero/build/release" --target wallet cryptonote_protocol rpc_base \
    net lmdb easylogging hardforks device_trezor multisig version randomx blocks checkpoints

# The external pb target declares its output in a different directory.
protoc --proto_path=proto --cpp_out=build/pb proto/message.proto
cmake -S external -B cmake-build-external -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_STANDARD=17
cmake --build cmake-build-external --target monero-cpp qrcodegen sqlite3 lua fmt
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target neroshop neroshopd

# Run the packaging tools without a FUSE mount, including the Qt plugin.
export APPIMAGE_EXTRACT_AND_RUN=1 PATH="$work:$PATH"
export QMAKE=/usr/lib/qt5/bin/qmake QML_SOURCES_PATHS="$PWD/qml"
# The previous AppImages needed a separate libusb install. linuxdeploy leaves the other two to the
# host, but minimal Debian 13 and openSUSE installs don't have them.
libs=()
for lib in libusb-1.0.so.0 libcom_err.so.2 libgpg-error.so.0; do libs+=(-l "$(gcc -print-file-name=$lib)"); done
linuxdeploy --appdir "$app" -d assets/neroshop.desktop -i assets/neroshop.png \
    -e build/neroshop -e build/neroshopd -e /usr/bin/pgrep -e /usr/bin/tor "${libs[@]}" --plugin qt

# Include indirect imports from the dialogs and plugins loaded only on demand.
plugins=$("$QMAKE" -query QT_INSTALL_PLUGINS)
qml=$("$QMAKE" -query QT_INSTALL_QML)
mkdir -p "$usr/qml" "$usr/plugins/platforms"
cp -an "$qml"/{Qt,QtGraphicalEffects,QtQml*,QtQuick*} "$usr/qml/"
cp -an "$plugins"/{iconengines,imageformats,xcbglintegrations,wayland-*-client,wayland-shell-integration} "$usr/plugins/"
cp -an "$plugins"/platforms/libq{xcb,wayland*}.so "$usr/plugins/platforms/"
# --deploy-deps-only doesn't look into subdirectories.
deps=()
while read -r dir; do deps+=(--deploy-deps-only "$dir"); done \
    < <(find "$usr/qml" "$usr/plugins" -name '*.so' -printf '%h\n' | sort -u)
linuxdeploy --appdir "$app" "${deps[@]}"
for module in Qt/labs/platform QtGraphicalEffects QtQuick.2 QtQuick/{Controls.2,Dialogs,Layouts,Shapes,Window.2}; do
    test -s "$usr/qml/$module/qmldir" || { echo "Missing QML module: $module" >&2; exit 1; }
done
for plugin in imageformats/libqsvg iconengines/libqsvgicon platforms/libqxcb platforms/libqwayland-generic; do
    test -s "$usr/plugins/$plugin.so" || { echo "Missing Qt plugin: $plugin" >&2; exit 1; }
done

# Keep linuxdeploy's system exclusions, in particular the host GL driver stack.
for lib in "$usr/lib"/{ld-linux*,libc.so.*,libGL.so.*,libEGL.so.*,libGLX*.so.*,libGLdispatch.so.*,libdrm.so.*,*_dri.so}; do
    if [[ -e $lib ]]; then echo "Unexpected system library: $lib" >&2; exit 1; fi
done

# TorManager starts tor/tor with an empty environment, so it needs its own RPATH.
mv "$usr/bin/tor" "$work/tor"
mkdir "$usr/bin/tor"
mv "$work/tor" "$usr/bin/tor/"
patchelf --force-rpath --set-rpath '$ORIGIN/../../lib' "$usr/bin/tor/tor"
env -i "$usr/bin/tor/tor" --version

install -Dm644 /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf "$usr/share/fonts/DejaVuSans.ttf"
for package in fonts-dejavu-core procps tor; do
    install -Dm644 "/usr/share/doc/$package/copyright" "$usr/share/doc/$package/copyright"
done
doc=$usr/share/doc/neroshop
install -Dm644 LICENSE "$doc/LICENSE"
for dir in external/{monero-cpp,cxxopts,fmt,json,stduuid,subprocess.h} assets/fonts/FontAwesome \
           "$monero" "$monero"/external/{randomx,db_drivers/liblmdb,easylogging++,trezor-common}; do
    for notice in "$dir"/LICENSE* "$dir"/COPYING* "$dir"/COPYRIGHT*; do
        [[ -f $notice ]] || continue
        install -m644 "$notice" "$doc/${dir##*/}-${notice##*/}"
    done
done
sed -n '1,/\*\//p' external/QR-Code-generator/cpp/qrcodegen.hpp > "$doc/qrcodegen-LICENSE"
sed -n '/^\* Copyright (C)/,/\*\//p' external/lua/src/lua.h > "$doc/lua-LICENSE"

cat > "$usr/bin/fonts.conf" <<'FONTCONFIG'
<fontconfig>
  <include ignore_missing="yes">/etc/fonts/fonts.conf</include>
  <dir prefix="relative">../share/fonts</dir>
</fontconfig>
FONTCONFIG

# Replace linuxdeploy's launcher. Both helper paths are relative to the working directory.
rm -f "$app/AppRun"
cat > "$app/AppRun" <<'APPRUN'
#!/bin/sh
set -eu
cd "$(dirname "$0")/usr/bin"
export PATH="$PWD:$PATH"
export LD_LIBRARY_PATH="$PWD/../lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$PWD/../plugins"
export QML2_IMPORT_PATH="$PWD/../qml"
export FONTCONFIG_FILE="$PWD/fonts.conf"
for bundle in /etc/ssl/certs/ca-certificates.crt /etc/pki/tls/certs/ca-bundle.crt \
              /etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem /etc/ca-certificates/extracted/tls-ca-bundle.pem \
              /etc/ssl/ca-bundle.pem /var/lib/ca-certificates/ca-bundle.pem /etc/ssl/cert.pem; do
    if [ -r "$bundle" ] && [ -s "$bundle" ]; then
        export SSL_CERT_FILE="${SSL_CERT_FILE:-$bundle}"
        export CURL_CA_BUNDLE="${CURL_CA_BUNDLE:-$SSL_CERT_FILE}"
        break
    fi
done
exec ./neroshop "$@"
APPRUN
chmod +x "$app/AppRun"

mkdir -p dist
image=neroshop-$arch.AppImage
ARCH=$arch appimagetool --runtime-file "$work/runtime" "$app" "dist/$image"
(cd dist && sha256sum "$image" > "$image.sha256")
