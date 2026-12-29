# Third-party software in the image

Made by `docker/third-party.sh` during the image build. The source code of mxl-browser-source is under the MIT licence (`LICENSE`); the software below keeps its own licences. In the image this file and the licence texts are in `/usr/share/doc/mxl-browser-source/`; a text is named here relative to that directory.

| Name | Version | Licence | Source | Use | Text |
| --- | --- | --- | --- | --- | --- |
| CEF | 144.0.21+g4f5b28c+chromium-144.0.7559.248 | BSD-3-Clause | https://github.com/chromiumembedded/cef | renders the page; shared library, its wrapper is in the binaries | `licenses/CEF.txt` |
| Chromium | as in CEF | many, listed per component | https://www.chromium.org | the browser engine inside CEF, with FFmpeg (LGPL-2.1-or-later) and the other parts named in the text | `cef/CREDITS.html` |
| MXL | 218ddaa0a08c12ffe75fc475ae65aa3d9eef16d7 | Apache-2.0 | https://github.com/dmf-mxl/mxl | shared library | `licenses/MXL.txt` |
| fmt | 12.2.1 | MIT | https://github.com/fmtlib/fmt | in libmxl | `licenses/fmt.txt` |
| spdlog | 1.17.0#1 | MIT | https://github.com/gabime/spdlog | in libmxl | `licenses/spdlog.txt` |
| stduuid | 1.2.3 | MIT | https://github.com/mariusbancila/stduuid | in libmxl | `licenses/stduuid.txt` |
| ms-gsl | 4.2.2 | MIT | https://github.com/microsoft/GSL | in libmxl | `licenses/ms-gsl.txt` |
| libuuid | 1.0.3#17 | BSD-3-Clause | https://sourceforge.net/projects/libuuid/ | in libmxl | `licenses/libuuid.txt` |
| picojson | 1.3.0 | BSD-2-Clause | https://github.com/kazuho/picojson | in the binary and in libmxl | `licenses/picojson.txt` |
| nmos-cpp | fe303849527394b03bdedc8f161f377fe458bb62 | Apache-2.0 | https://github.com/sony/nmos-cpp | in the binary, with the AMWA NMOS schemas (Apache-2.0) | `licenses/nmos-cpp.txt` |
| jwt-cpp | as in nmos-cpp | MIT | https://github.com/Thalhammer/jwt-cpp | in the binary | `licenses/jwt-cpp.txt` |
| nlohmann-json | 3.11.3 | MIT | https://github.com/nlohmann/json, https://github.com/pboettch/json-schema-validator | in the binary, with its schema validator | `licenses/nlohmann-json.txt` |
| websocketpp | 0.8.2-4 | BSD-3-Clause | https://github.com/zaphoyd/websocketpp | in the binary (headers) | `licenses/websocketpp.txt` |
| boost | 1.83.0-2.1ubuntu3.3 | BSL-1.0 | https://www.boost.org | in the binary (headers); its libraries are Ubuntu packages | `licenses/boost.txt` |
| jsoncons | 1.9.0 | BSL-1.0 | https://github.com/danielaparker/jsoncons | in the binary (headers): check of OGraf manifests | `licenses/jsoncons.txt` |
| miniz | 3.1.2 | MIT | https://github.com/richgel999/miniz | in the binary: OGraf ZIP uploads | `licenses/miniz.txt` |
| ograf-schemas | v1 | MIT | https://github.com/ebu/ograf | JSON schemas in the binary | `licenses/ograf-schemas.txt` |
| stb | image_write 1.16 | MIT or public domain | https://github.com/nothings/stb | in the binary: preview pictures | `licenses/stb.txt` |
| vue | 3.5.43 | MIT | https://github.com/vuejs/core | in the web UI | `licenses/vue.txt` |
| gsap | 3.12.5 | GreenSock standard licence | https://gsap.com/standard-license | core and CSSPlugin in the test page `templates/frameloop`, from the EBU OGraf examples | `licenses/gsap.txt` |

The image `<version>-codecs` has a CEF build of the same version made by this project, which also decodes H.264 and H.265 (FFmpeg) and encodes H.264 (OpenH264, BSD-2-Clause). How it is built, with the patches, and the warning about patents: `docs/proprietary-codecs.md`.

The rest of the image are packages of Ubuntu 24.04, among them the C++ REST SDK (MIT), Boost (BSL-1.0), OpenSSL (Apache-2.0), libsamplerate (BSD-2-Clause), NSS (MPL-2.0), GLib and Avahi (LGPL) and the fonts DejaVu, Liberation 2 and Noto. Programs of the Ubuntu base system, such as bash, are under the GPL; the function does not link them. The names and versions of all packages are in `ubuntu-packages.txt` next to this file in the image, their licence texts in `/usr/share/doc/<package>/copyright`, their sources at https://launchpad.net/ubuntu.
