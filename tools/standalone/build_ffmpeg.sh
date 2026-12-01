#!/usr/bin/env bash
# Builds a small static ffmpeg + ffprobe with only what actionmax_tool.py uses, for
# the standalone converter (.github/workflows/converter.yml). Runs on Linux, macOS and
# Windows (MSYS2 MINGW64).
#
#   build_ffmpeg.sh <ffmpeg source dir> <install dir>
#
# What the script needs from them:
#   ffprobe  the size of each video's first stream
#   ffmpeg   decode the clip (the VIDEO_EXT containers: .m2v .mpg .mp4 .mkv .ogv .avi
#            .m4v .mov), yadif + crop + fps + scale (lanczos), encode JPEG (mjpeg,
#            -q:v 6) into numbered files; decode the .ogg (or the clip's own sound)
#            to raw 16-bit mono PCM at 22050 Hz
# Everything else is left out (--disable-everything), and nothing external is linked
# (--disable-autodetect), so the binaries are self-contained. No GPL part is enabled:
# this build is LGPL 2.1+.
set -euo pipefail
src=$(cd "$1" && pwd)
prefix=$(mkdir -p "$2" && cd "$2" && pwd)
build="${BUILD_DIR:-$src/../ffmpeg-build}"
mkdir -p "$build" && cd "$build"

list() { local IFS=,; echo "$*"; }
demuxers=(mpegvideo mpegps ogg mov matroska avi)
decoders=(mpeg1video mpeg2video mpeg4 h264 hevc theora vp8 vp9 msmpeg4v3 mjpeg
          vorbis opus aac mp3 mp2 ac3 flac pcm_s16le pcm_s16be pcm_u8)
parsers=(mpegvideo mpeg4video h264 hevc vp8 vp9 vorbis opus aac mpegaudio ac3 flac)
encoders=(mjpeg pcm_s16le)
muxers=(image2 pcm_s16le)   # (pcm_s16le = the "-f s16le" output)
filters=(yadif crop fps scale format null aresample aformat anull)

extra=()
case "$(uname -s)" in
  MINGW*|MSYS*) extra+=(--target-os=mingw32 --extra-ldflags=-static) ;;
  Linux)        extra+=(--extra-ldflags=-static-libgcc) ;;
esac

"$src/configure" --prefix="$prefix" \
  --disable-everything --disable-autodetect --disable-network --disable-doc \
  --disable-debug --disable-shared --enable-static --disable-ffplay \
  --enable-ffmpeg --enable-ffprobe \
  --enable-avcodec --enable-avformat --enable-avfilter --enable-swscale --enable-swresample \
  --enable-protocol=file,pipe \
  --enable-demuxer="$(list "${demuxers[@]}")" \
  --enable-decoder="$(list "${decoders[@]}")" \
  --enable-parser="$(list "${parsers[@]}")" \
  --enable-encoder="$(list "${encoders[@]}")" \
  --enable-muxer="$(list "${muxers[@]}")" \
  --enable-filter="$(list "${filters[@]}")" \
  ${extra[@]+"${extra[@]}"}   # (macOS bash 3.2: an empty array is "unbound" under set -u)
make -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
make install
ls -la "$prefix/bin"
