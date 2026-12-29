#!/bin/bash
# Writes the list of the third-party software in the image and the licence texts:
#   docker/third-party.sh OUT  ->  OUT/THIRD_PARTY_NOTICES.md, OUT/licenses/<name>.txt
# Runs in the build stage of docker/Dockerfile, which has all the sources; a missing licence text ends it
# with an error. The copy in the repository is the output of the last run (README "License").
set -euo pipefail
out=$1
repo=$(cd "$(dirname "$0")/.." && pwd)
: "${MXL_REF:?}" "${NMOS_CPP_REF:?}" "${CEF_VERSION:?}"
: "${MXL_SRC:=/tmp/mxl}" "${NMOS_SRC:=/opt/nmos-cpp}" "${CEF_SRC:=/opt/cef}" "${VUE_LICENSE:=/tmp/vue-LICENSE}"
vcpkg=$MXL_SRC/build/vcpkg_installed/x64-linux/share
vendored=$repo/third_party
nmos_vendored=$NMOS_SRC/Development/third_party
mkdir -p "$out/licenses"
list=$out/THIRD_PARTY_NOTICES.md

# row <name> <version> <licence> <source> <use> <file with the licence text>
row() {
    cp "$6" "$out/licenses/$1.txt"
    echo "| $1 | $2 | $3 | $4 | $5 | \`licenses/$1.txt\` |" >> "$list"
}
port() { sed -n "/\"versionInfo\"/{s/.*: \"\(.*\)\".*/\1/p;q}" "$vcpkg/$1/vcpkg.spdx.json"; }
package() { dpkg-query -W -f '${Version}' "$1"; }
mit() { printf '%s\n\n' "$1"; sed -n '/^Permission is hereby granted/,$p' "$vcpkg/fmt/copyright" | sed '/^--- Optional/,$d'; }

cat > "$list" <<'TEXT'
# Third-party software in the image

Made by `docker/third-party.sh` during the image build. The source code of mxl-browser-source is under the MIT licence (`LICENSE`); the software below keeps its own licences. In the image this file and the licence texts are in `/usr/share/doc/mxl-browser-source/`; a text is named here relative to that directory.

| Name | Version | Licence | Source | Use | Text |
| --- | --- | --- | --- | --- | --- |
TEXT

row CEF "$CEF_VERSION" BSD-3-Clause https://github.com/chromiumembedded/cef "renders the page; shared library, its wrapper is in the binaries" "$CEF_SRC/LICENSE.txt"
echo "| Chromium | as in CEF | many, listed per component | https://www.chromium.org | the browser engine inside CEF, with FFmpeg (LGPL-2.1-or-later) and the other parts named in the text | \`cef/CREDITS.html\` |" >> "$list"
row MXL "$MXL_REF" Apache-2.0 https://github.com/dmf-mxl/mxl "shared library" "$MXL_SRC/LICENSE.txt"
row fmt "$(port fmt)" MIT https://github.com/fmtlib/fmt "in libmxl" "$vcpkg/fmt/copyright"
row spdlog "$(port spdlog)" MIT https://github.com/gabime/spdlog "in libmxl" "$vcpkg/spdlog/copyright"
row stduuid "$(port stduuid)" MIT https://github.com/mariusbancila/stduuid "in libmxl" "$vcpkg/stduuid/copyright"
row ms-gsl "$(port ms-gsl)" MIT https://github.com/microsoft/GSL "in libmxl" "$vcpkg/ms-gsl/copyright"
row libuuid "$(port libuuid)" BSD-3-Clause https://sourceforge.net/projects/libuuid/ "in libmxl" /usr/share/doc/uuid-dev/copyright
row picojson 1.3.0 BSD-2-Clause https://github.com/kazuho/picojson "in the binary and in libmxl" "$vcpkg/picojson/copyright"
row nmos-cpp "$NMOS_CPP_REF" Apache-2.0 https://github.com/sony/nmos-cpp "in the binary, with the AMWA NMOS schemas (Apache-2.0)" "$NMOS_SRC/LICENSE"
mit "$(sed -n '/^# jwt-cpp/,$p' "$nmos_vendored/jwt-cpp/README.md")" > "$out/jwt-cpp.tmp"
row jwt-cpp "as in nmos-cpp" MIT https://github.com/Thalhammer/jwt-cpp "in the binary" "$out/jwt-cpp.tmp"
mit "$(cat "$nmos_vendored/nlohmann/README.md")" > "$out/nlohmann.tmp"
row nlohmann-json 3.11.3 MIT "https://github.com/nlohmann/json, https://github.com/pboettch/json-schema-validator" "in the binary, with its schema validator" "$out/nlohmann.tmp"
rm "$out/jwt-cpp.tmp" "$out/nlohmann.tmp"
row websocketpp "$(package libwebsocketpp-dev)" BSD-3-Clause https://github.com/zaphoyd/websocketpp "in the binary (headers)" /usr/share/doc/libwebsocketpp-dev/copyright
row boost "$(package libboost1.83-dev)" BSL-1.0 https://www.boost.org "in the binary (headers); its libraries are Ubuntu packages" /usr/share/doc/libboost1.83-dev/copyright
row jsoncons 1.9.0 BSL-1.0 https://github.com/danielaparker/jsoncons "in the binary (headers): check of OGraf manifests" "$vendored/jsoncons/LICENSE"
row miniz 3.1.2 MIT https://github.com/richgel999/miniz "in the binary: OGraf ZIP uploads" "$vendored/miniz/LICENSE"
row ograf-schemas v1 MIT https://github.com/ebu/ograf "JSON schemas in the binary" "$vendored/ograf/LICENSE"
row stb "image_write 1.16" "MIT or public domain" https://github.com/nothings/stb "in the binary: preview pictures" <(sed -n '/^This software is available under 2 licenses/,/^\*\//p' "$vendored/stb/stb_image_write.h")
row vue "$(sed -n '/"node_modules\/vue": {/,/}/s/.*"version": "\(.*\)".*/\1/p' "$repo/web/package-lock.json")" MIT https://github.com/vuejs/core "in the web UI" "$VUE_LICENSE"
row gsap 3.12.5 "GreenSock standard licence" https://gsap.com/standard-license "core and CSSPlugin in the test page \`templates/frameloop\`, from the EBU OGraf examples" <(sed -n '/^\/\*!/,/\*\//p' "$repo/templates/frameloop/lib/gsap-core.js")

cat >> "$list" <<'TEXT'

The image `<version>-codecs` has a CEF build of the same version made by this project, which also decodes H.264 and H.265 (FFmpeg) and encodes H.264 (OpenH264, BSD-2-Clause). How it is built, with the patches, and the warning about patents: `docs/proprietary-codecs.md`.

The rest of the image are packages of Ubuntu 24.04, among them the C++ REST SDK (MIT), Boost (BSL-1.0), OpenSSL (Apache-2.0), libsamplerate (BSD-2-Clause), NSS (MPL-2.0), GLib and Avahi (LGPL) and the fonts DejaVu, Liberation 2 and Noto. Programs of the Ubuntu base system, such as bash, are under the GPL; the function does not link them. The names and versions of all packages are in `ubuntu-packages.txt` next to this file in the image, their licence texts in `/usr/share/doc/<package>/copyright`, their sources at https://launchpad.net/ubuntu.
TEXT
if find "$out/licenses" -type f -size -40c | grep .; then
    echo "licence text missing or empty" >&2
    exit 1
fi
chmod -R a+rX "$out"
