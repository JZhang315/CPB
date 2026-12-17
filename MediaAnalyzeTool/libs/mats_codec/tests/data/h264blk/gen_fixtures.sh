#!/bin/bash
# Regenerates the H264BlockParser test fixtures (synthetic content, libx264). Usage: gen_fixtures.sh [outdir]
set -eu
OUT=${1:-$(dirname "$0")}
PAN="mandelbrot=s=640x480:r=25,crop=176:144:x='mod(t*97,400)':y='mod(t*41,300)',format=yuv420p"
TST="testsrc2=s=176x144:r=25"
IL="testsrc2=s=176x144:r=50,tinterlace=mode=interleave_top"   # real interlaced content (field MBs)
enc() {  # name src frames args...
  local name=$1 src=$2 n=$3; shift 3
  ffmpeg -hide_banner -loglevel error -y -f lavfi -i "$src" -frames:v "$n" -c:v libx264 "$@" -f h264 "$OUT/$name.264"
}
enc cavlc_baseline_slices "$PAN" 10 -profile:v baseline -x264-params slices=3:ref=3:partitions=all -crf 24
enc cavlc_high_8x8_b      "$TST" 10 -profile:v high -coder 0 -x264-params 8x8dct=1:bframes=2:ref=2 -crf 26
enc cavlc_mbaff_8x8       "$IL" 10 -profile:v high -coder 0 -flags +ildct+ilme -x264-params tff=1:bframes=2 -crf 24
enc cabac_main_bpyramid   "$TST" 12 -profile:v main -x264-params bframes=3:b-pyramid=normal:weightb=1:ref=3 -crf 26
enc cabac_high_spatial    "$PAN" 12 -profile:v high -x264-params direct=spatial:bframes=3:partitions=all:weightp=2:ref=3:me=umh -crf 22
enc cabac_high_temporal   "$PAN" 12 -profile:v high -x264-params direct=temporal:bframes=3:ref=3 -crf 22
enc cabac_mbaff_temporal  "$IL" 12 -profile:v high -flags +ildct+ilme -x264-params tff=1:bframes=3:direct=temporal:slices=2 -crf 22
enc cabac_mbaff_bff       "$IL" 10 -profile:v high -flags +ildct+ilme -x264-params bff=1:bframes=2:direct=spatial -crf 26
enc cabac_high10_aq       "$PAN" 10 -pix_fmt yuv420p10le -x264-params bframes=2:aq-mode=2:constrained-intra=1 -crf 24
enc cabac_422_8x8         "$PAN" 8  -pix_fmt yuv422p -x264-params bframes=2 -crf 24
enc cavlc_444_8x8         "$TST" 6  -pix_fmt yuv444p -coder 0 -x264-params bframes=1 -crf 28
enc cabac_444_lossless    "$TST" 3  -pix_fmt yuv444p -qp 0
enc cabac_mono            "$TST" 8  -pix_fmt gray -x264-params bframes=2 -crf 26
enc cabac_pcm_lossless    "testsrc2=s=64x64:r=25,noise=alls=60:allf=t" 3 -qp 0
