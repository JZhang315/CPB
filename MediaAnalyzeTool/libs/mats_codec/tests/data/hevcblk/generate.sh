#!/bin/bash
# Regenerates the HevcBlockParser test fixtures (x265 encodes of FFmpeg's synthetic testsrc2 pattern).
set -e
cd "$(dirname "$0")"
g() { ffmpeg -hide_banner -loglevel error -f lavfi -i "$2" -frames:v $3 -pix_fmt $4 -c:v libx265 -x265-params "log-level=error:$5" -f hevc -y $1.265; }
g bframes_aq "testsrc2=size=192x128:rate=25" 12 yuv420p "bframes=4:b-pyramid=1:ref=3:aq-mode=2:qg-size=16:amp=1:rect=1:max-merge=5:weightp=1:wpp=1:keyint=12"
g cqp_slices_10bit "testsrc2=size=192x128:rate=25" 6 yuv420p10le "qp=32:aq-mode=0:cutree=0:slices=3:bframes=2:sao=0"
g lossless_intra "testsrc2=size=128x96:rate=25" 3 yuv420p "lossless=1:bframes=0:keyint=2"
# static picture (first testsrc2 frame looped) panned by 4 luma samples per frame -> mv (+16, 0) quarter samples
g pan "testsrc2=size=480x320:rate=25,trim=end_frame=1,loop=loop=-1:size=1:start=0,setpts=N/25/TB,crop=256:160:x='n*4':y=0" 8 yuv420p "bframes=0:aq-mode=0:keyint=100:wpp=0"
g main422_10 "testsrc2=size=128x96:rate=25" 4 yuv422p10le "bframes=1:tskip=1"
g ctu16_tskip "testsrc2=size=160x96:rate=25" 5 yuv420p "ctu=16:min-cu-size=8:tskip=1:bframes=2:signhide=0:temporal-mvp=1"
