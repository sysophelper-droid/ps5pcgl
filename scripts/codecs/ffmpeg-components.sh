# SPDX-License-Identifier: GPL-3.0-or-later
# PS5 PC Game Launcher - FFmpeg's configure options shared by the PS5 build
# (build-codecs-ps5.sh) and the host test's Linux build (host-test.sh), so both
# decode with the same components. LGPL-2.1-or-later only: never --enable-gpl,
# --enable-version3 or --enable-nonfree (the builds check config.h).
# The decoders, demuxers, parsers and bitstream filters (docs/research/VIDEO_CODECS.md
# section 2): H.264 + AAC in MP4 (Unity, Media Foundation), VP8/VP9 in Matroska/WebM.
# h264_mp4toannexb and null are what winedmo's demuxer asks for (unix_demuxer.c).
FFMPEG_COMPONENTS="--enable-pic --enable-static --disable-shared --disable-programs --disable-doc
 --disable-network --disable-autodetect --disable-everything --disable-debug
 --disable-avdevice --disable-avfilter --disable-swscale
 --enable-avcodec --enable-avformat --enable-avutil --enable-swresample
 --enable-demuxer=mov,matroska
 --enable-decoder=h264,aac,vp8,vp9
 --enable-parser=h264,aac,vp8,vp9
 --enable-bsf=h264_mp4toannexb,null,vp9_superframe_split
 --enable-protocol=file
 --disable-x86asm"
