#!/usr/bin/env bash
# Build the replaceable LGPL media DLLs with the local MSYS2 UCRT64 toolchain.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$(pwd)
prefix="$root/.deps/media-stack"
work="$root/build/media-stack"
export PATH="/ucrt64/bin:/usr/bin:$PATH"
export PKG_CONFIG_PATH="$(cygpath -m "$prefix/lib/pkgconfig")"
export LC_ALL=C
mkdir -p "$work/ffmpeg" "$prefix"
component=${1:-all}

# Only the configuration strings shipped in the DLLs need a relative prefix.
# Keep the actual install paths and pkg-config files intact.
relativize_prefix() {
    sed -i -E '/^#define (FFMPEG_)?CONFIGURATION /s@[A-Za-z]:/[^" ]*/\.deps/media-stack@.deps/media-stack@g' "$1"
}

if [[ "$component" == ffmpeg || "$component" == all ]]; then
    cd "$work/ffmpeg"
    file_map="-ffile-prefix-map=$(cygpath -m "$root/.deps/ffmpeg-7.1")=ffmpeg-7.1"
    if ! grep -Fq -- "$file_map" ffbuild/config.mak 2>/dev/null; then
        CFLAGS="${CFLAGS:-} $file_map" \
        "$root/.deps/ffmpeg-7.1/configure" --prefix="$(cygpath -m "$prefix")" --target-os=mingw32 \
            --disable-everything --disable-autodetect --disable-programs --disable-doc \
            --disable-debug --disable-static --enable-shared --enable-network --enable-schannel \
            --enable-zlib --enable-d3d11va --enable-dxva2 --disable-avdevice \
            --enable-decoder=h264,hevc,aac,mp3,flv,h263,mpeg2video,pcm_s16le,png,mjpeg \
            --enable-hwaccel=h264_d3d11va,h264_d3d11va2,hevc_d3d11va,hevc_d3d11va2 \
            --enable-encoder=png,mjpeg --enable-parser=h264,hevc,aac,aac_latm,mpegaudio,mpegvideo \
            --enable-demuxer=flv,live_flv,hls,mov,mpegts,matroska,aac,mp3 \
            --enable-muxer=flv,image2,mp4 --enable-bsf=aac_adtstoasc,extract_extradata,h264_mp4toannexb,hevc_mp4toannexb \
            --enable-protocol=file,http,https,tcp,tls,crypto \
            --enable-filter=scale,format,aformat,aresample,atempo,volume,anull,null,crop,transpose,hflip,vflip,yadif
        relativize_prefix config.h
    fi
    make -j12
    make install
fi

configure_meson() {
    local output=$1 source=$2
    shift 2
    local mode=()
    [[ ! -e "$output/build.ninja" ]] || mode+=(--reconfigure)
    meson setup "${mode[@]}" "$(cygpath -m "$output")" "$(cygpath -m "$source")" \
        --prefix "$(cygpath -m "$prefix")" --buildtype=release --strip \
        -Dauto_features=disabled "$@"
    if [[ "$output" == "$work/mpv" ]]; then
        relativize_prefix "$output/config.h"
    fi
    ninja -C "$output" -j12 install
}

if [[ "$component" == placebo || "$component" == all ]]; then
    configure_meson "$work/placebo" "$root/.deps/libplacebo-7.349.0" \
        -Dopengl=enabled -Ddemos=false -Dtests=false
fi
if [[ "$component" == mpv || "$component" == all ]]; then
    configure_meson "$work/mpv" "$root/.deps/mpv-0.40.0" \
        "-Dc_args=-ffile-prefix-map=$(cygpath -m "$prefix")=media-stack" \
        -Dgpl=false -Dcplayer=false -Dlibmpv=true -Dgl=enabled -Dplain-gl=enabled \
        -Dgl-win32=enabled -Degl-angle=enabled \
        -Dd3d-hwaccel=enabled -Dwasapi=enabled -Dwin32-threads=enabled \
        -Djpeg=enabled -Dzlib=enabled -Diconv=enabled
fi

if [[ "$component" == all ]]; then
    # Windows assertions can embed wide filenames as well as narrow strings.
    local_root=$(cygpath -m "$root")
    for dll in "$prefix"/bin/*.dll; do
        if tr -d '\000' < "$dll" | grep -Fai -- "$local_root/" >/dev/null; then
            echo "Local build path found in ${dll##*/}" >&2
            exit 1
        fi
    done
fi
