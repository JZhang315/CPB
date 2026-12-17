#!/usr/bin/env bash
# Generates test media into <repo>/testdata using ffmpeg. Idempotent: skips files that exist.
set -u
HERE="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$HERE/testdata}"
mkdir -p "$OUT"
FF="ffmpeg -hide_banner -loglevel error -y"
gen() { local f="$OUT/$1"; shift; if [ -s "$f" ]; then echo "skip $f"; else echo "gen  $f"; $FF "$@" "$f" || echo "FAILED: $f"; fi; }
DUR=8
VSRC="-f lavfi -i testsrc2=size=640x360:rate=25"
VSRC2="-f lavfi -i smptebars=size=640x360:rate=25"
ASRC="-f lavfi -i sine=frequency=1000:sample_rate=48000"
ASRC2="-f lavfi -i sine=frequency=440:sample_rate=48000"

# --- MPEG-TS: two programs (H.264+AAC, MPEG-2+MP2), CBR with null packets, SDT service names
gen ts_multi.ts $VSRC $VSRC2 $ASRC $ASRC2 -t $DUR \
  -map 0:v -map 2:a -map 1:v -map 3:a \
  -c:v:0 libx264 -preset veryfast -b:v:0 1500k -g 25 -bf 2 -x264-params "nal-hrd=cbr:force-cfr=1" -c:a:0 aac -b:a:0 128k \
  -c:v:1 mpeg2video -b:v:1 2000k -g 15 -bf 2 -c:a:1 mp2 -b:a:1 192k \
  -program title="MATS Service One":program_num=1:st=0:st=1 \
  -program title="MATS Service Two":program_num=2:st=2:st=3 \
  -metadata service_provider="MATS" -muxrate 6000000 -pcr_period 20 -pat_period 0.1 -sdt_period 0.5 \
  -f mpegts
# --- MPEG-TS: HEVC + AC-3, 10-bit
gen ts_hevc.ts $VSRC $ASRC -t $DUR -c:v libx265 -preset ultrafast -pix_fmt yuv420p10le -b:v 2000k -g 50 -x265-params "log-level=error" -c:a ac3 -b:a 192k -f mpegts
# --- MPEG-TS: AV1 (if muxer supports) + Opus
gen ts_av1.ts $VSRC $ASRC -t 4 -c:v libsvtav1 -preset 12 -b:v 1000k -g 50 -c:a libopus -b:a 96k -f mpegts
# --- MPEG-TS: H.264 with SCTE-35 style private PID is not producible with ffmpeg; tests synthesise sections.
# --- MPEG-TS with DVB subtitles/teletext not generated.
# --- MPEG-PS
gen ps_mpeg2.mpg $VSRC $ASRC -t $DUR -c:v mpeg2video -b:v 2000k -g 15 -bf 2 -c:a mp2 -b:a 192k -f vob
# --- Elementary streams
gen es_h264.264 $VSRC -t 4 -c:v libx264 -preset veryfast -b:v 1000k -g 25 -bf 2 -x264-params "aud=1" -f h264
gen es_hevc.265 $VSRC -t 4 -c:v libx265 -preset ultrafast -b:v 1000k -g 25 -x265-params "log-level=error" -f hevc
gen es_mpeg2.m2v $VSRC -t 4 -c:v mpeg2video -b:v 2000k -g 15 -bf 2 -f mpeg2video
gen es_av1.obu $VSRC -t 2 -c:v libsvtav1 -preset 12 -b:v 800k -g 25 -f obu
gen es_av1.ivf $VSRC -t 2 -c:v libsvtav1 -preset 12 -b:v 800k -g 25 -f ivf
gen es_vp9.ivf $VSRC -t 2 -c:v libvpx-vp9 -b:v 800k -g 25 -deadline realtime -cpu-used 8 -f ivf
# (committed VP9 fixtures in libs/mats_codec/tests/data: vp9_320x240_p0.ivf = 2-pass -auto-alt-ref 1 -lag-in-frames 16 (hidden
#  alt-ref superframes); *.ref.txt = ffmpeg -i X.ivf -c copy -bsf:v trace_headers -f null - , reduced to one line per frame)
gen es_aac.aac $ASRC -t 4 -c:a aac -b:a 128k -f adts
gen es_ac3.ac3 $ASRC -t 4 -c:a ac3 -b:a 192k -f ac3
gen es_mp2.mp2 $ASRC -t 4 -c:a mp2 -b:a 192k -f mp2
# --- Containers
gen mp4_h264.mp4 $VSRC $ASRC -t $DUR -c:v libx264 -preset veryfast -b:v 1200k -g 25 -bf 2 -c:a aac -b:a 128k -movflags +faststart -f mp4
gen mp4_hevc_frag.mp4 $VSRC $ASRC -t 4 -c:v libx265 -preset ultrafast -b:v 1200k -x265-params "log-level=error" -tag:v hvc1 -c:a aac -movflags "frag_keyframe+empty_moov+default_base_moof" -f mp4
gen mov_h264.mov $VSRC $ASRC -t 4 -c:v libx264 -preset veryfast -b:v 1200k -c:a aac -f mov
gen mkv_hevc.mkv $VSRC $ASRC -t 4 -c:v libx265 -preset ultrafast -b:v 1200k -x265-params "log-level=error" -c:a ac3 -f matroska
gen webm_av1.webm $VSRC $ASRC -t 2 -c:v libsvtav1 -preset 12 -b:v 800k -c:a libopus -f webm
gen avi_mpeg4.avi $VSRC $ASRC -t 4 -c:v mpeg4 -b:v 1200k -c:a mp3 -b:a 128k -f avi
# --- Raw YUV (reference + lossy decoded version) for quality metrics / YUV viewer
gen yuv_ref_320x240_i420.yuv -f lavfi -i testsrc2=size=320x240:rate=25 -t 2 -pix_fmt yuv420p -f rawvideo
if [ -s "$OUT/yuv_ref_320x240_i420.yuv" ] && [ ! -s "$OUT/yuv_dist_320x240_i420.yuv" ]; then
  echo "gen  $OUT/yuv_dist_320x240_i420.yuv"
  $FF -f rawvideo -pix_fmt yuv420p -s 320x240 -r 25 -i "$OUT/yuv_ref_320x240_i420.yuv" -c:v libx264 -preset veryfast -crf 35 -f h264 "$OUT/yuv_dist_tmp.264" && \
  $FF -i "$OUT/yuv_dist_tmp.264" -pix_fmt yuv420p -f rawvideo "$OUT/yuv_dist_320x240_i420.yuv"; rm -f "$OUT/yuv_dist_tmp.264"
fi
gen yuv_ref_320x240_i420_10le.yuv -f lavfi -i testsrc2=size=320x240:rate=25 -t 1 -pix_fmt yuv420p10le -f rawvideo
gen yuv_ref_320x240_nv12.yuv -f lavfi -i testsrc2=size=320x240:rate=25 -t 1 -pix_fmt nv12 -f rawvideo
gen yuv_ref_320x240_yuyv.yuv -f lavfi -i testsrc2=size=320x240:rate=25 -t 1 -pix_fmt yuyv422 -f rawvideo
# --- Audio for loudness / silence tests
# -23 LUFS target: a 1 kHz sine at -23 dBFS peak yields ~ -26 LUFS (K-weighting +0 dB at 1 kHz, RMS = peak-3dB) -> use -20 dBFS peak => ~-23 LUFS
gen audio_sine_m23lufs.wav -f lavfi -i "sine=frequency=1000:sample_rate=48000" -t 10 -af "volume=-20dB" -ac 2 -c:a pcm_s16le -f wav
gen audio_silence_gap.wav -f lavfi -i "sine=frequency=1000:sample_rate=48000" -t 9 -af "volume=-20dB,volume=enable='between(t,3,6)':volume=0" -ac 2 -c:a pcm_s16le -f wav
gen audio_clipping.wav -f lavfi -i "sine=frequency=1000:sample_rate=48000" -t 3 -af "volume=+24dB" -ac 2 -c:a pcm_s16le -f wav
# --- Video with black and frozen segments for QC detectors (8 s: 0-2 normal, 2-4 black, 4-6 frozen, 6-8 normal)
if [ ! -s "$OUT/qc_black_freeze.mp4" ]; then
  echo "gen  $OUT/qc_black_freeze.mp4"
  $FF -f lavfi -i "testsrc2=size=320x240:rate=25" -t 2 -pix_fmt yuv420p -f rawvideo "$OUT/_seg_a.yuv"
  $FF -f lavfi -i "color=black:size=320x240:rate=25" -t 2 -pix_fmt yuv420p -f rawvideo "$OUT/_seg_b.yuv"
  $FF -f lavfi -i "testsrc2=size=320x240:rate=25" -t 0.04 -pix_fmt yuv420p -f rawvideo "$OUT/_seg_c1.yuv"
  : > "$OUT/_seg_c.yuv"; for i in $(seq 1 50); do cat "$OUT/_seg_c1.yuv" >> "$OUT/_seg_c.yuv"; done
  cat "$OUT/_seg_a.yuv" "$OUT/_seg_b.yuv" "$OUT/_seg_c.yuv" "$OUT/_seg_a.yuv" > "$OUT/_qc.yuv"
  $FF -f rawvideo -pix_fmt yuv420p -s 320x240 -r 25 -i "$OUT/_qc.yuv" -f lavfi -i "sine=frequency=1000:sample_rate=48000" -t 8 -af "volume=-20dB,volume=enable='between(t,2,4)':volume=0" -ac 2 -c:v libx264 -preset veryfast -crf 20 -g 25 -c:a aac -b:a 128k -shortest -f mp4 "$OUT/qc_black_freeze.mp4"
  rm -f "$OUT"/_seg_*.yuv "$OUT/_qc.yuv"
fi
echo "done -> $OUT"; ls -la "$OUT"
