# MATS command line tools. Each tool is a console executable in apps/cli/<tool>/ linked against the mats
# libraries it needs. Tools whose required libraries are not available (e.g. mats_media when FFmpeg is off) are
# skipped; optional libraries are detected and announced to the sources through MATS_CLI_HAVE_* definitions.

# mats_add_cli(<name> SOURCES ... DEPS <required targets> [OPTIONAL_DEPS <target>=<DEFINE> ...])
function(mats_add_cli name)
  cmake_parse_arguments(ARG "" "" "SOURCES;DEPS;OPTIONAL_DEPS" ${ARGN})
  foreach(f ${ARG_SOURCES})
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${f}")
      message(WARNING "${name}: source ${f} missing - tool skipped")
      return()
    endif()
  endforeach()
  foreach(d ${ARG_DEPS})
    if(NOT TARGET ${d})
      message(STATUS "${name}: required library ${d} not available - tool skipped")
      return()
    endif()
  endforeach()
  add_executable(${name} ${ARG_SOURCES})
  target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(${name} PRIVATE mats::flags ${ARG_DEPS})
  foreach(opt ${ARG_OPTIONAL_DEPS})
    string(REPLACE "=" ";" _pair "${opt}")
    list(GET _pair 0 _tgt)
    list(GET _pair 1 _def)
    if(TARGET ${_tgt})
      target_link_libraries(${name} PRIVATE ${_tgt})
      target_compile_definitions(${name} PRIVATE ${_def}=1)
    endif()
  endforeach()
  set_target_properties(${name} PROPERTIES FOLDER "apps/cli")
  install(TARGETS ${name} RUNTIME DESTINATION bin)
endfunction()

# mats-streameye: native ES analysis; container/TS input through mats_media (optional), avcC/hvcC lookup
# through mats_container (optional).
mats_add_cli(mats-streameye
  SOURCES streameye/main.cpp common/CliArgs.h common/CliCommon.h
  DEPS mats::mats_core mats::mats_codec
  OPTIONAL_DEPS mats::mats_media=MATS_CLI_HAVE_MEDIA mats::mats_container=MATS_CLI_HAVE_CONTAINER)

# mats-vqe: raw YUV through mats_yuv; any FFmpeg readable input through mats_media (optional).
mats_add_cli(mats-vqe
  SOURCES vqe/main.cpp common/CliArgs.h common/CliCommon.h
  DEPS mats::mats_core mats::mats_yuv mats::mats_quality
  OPTIONAL_DEPS mats::mats_media=MATS_CLI_HAVE_MEDIA)

# mats-qc: needs decoded audio/video -> mats_media (FFmpeg). Without FFmpeg only WAV files can be checked.
mats_add_cli(mats-qc
  SOURCES qc/main.cpp common/CliArgs.h common/CliCommon.h
  DEPS mats::mats_core mats::mats_qc
  OPTIONAL_DEPS mats::mats_media=MATS_CLI_HAVE_MEDIA)

# mats-analyze: TS/PS stream analyzer (files and live URLs through mats_net).
mats_add_cli(mats-analyze
  SOURCES analyze/main.cpp common/CliArgs.h common/CliCommon.h common/CliInterrupt.h
  DEPS mats::mats_core mats::mats_ts mats::mats_net)

# mats-monitor: 24/7 headless monitoring daemon (mats_net inputs -> TsAnalyzer -> MonitorEngine / WebDashboard).
# Loudness (--decode-audio) and thumbnails (--thumbnails) need mats_media (+ mats_qc for loudness).
mats_add_cli(mats-monitor
  SOURCES monitor/main.cpp common/CliArgs.h common/CliCommon.h common/CliInterrupt.h
  DEPS mats::mats_core mats::mats_ts mats::mats_net mats::mats_monitor
  OPTIONAL_DEPS mats::mats_media=MATS_CLI_HAVE_MEDIA mats::mats_qc=MATS_CLI_HAVE_QC)

# ------------------------------------------------------------------ smoke tests (testdata/ must exist at configure time)
if(MATS_BUILD_TESTS)
  set(_td "${CMAKE_SOURCE_DIR}/testdata")
  set(_out "${CMAKE_CURRENT_BINARY_DIR}/smoke")
  file(MAKE_DIRECTORY "${_out}")

  # mats_cli_smoke(<test> <tool> [FILES <testdata files>] [ARGS <arguments>] [EXPECT <exit codes>] [REGEX <regex>])
  # The test is only registered when the tool target and all testdata files exist. It runs in testdata/ through
  # RunSmoke.cmake, which checks the exit code (default 0) and, optionally, the output.
  function(mats_cli_smoke test tool)
    cmake_parse_arguments(ARG "" "REGEX" "FILES;ARGS;EXPECT" ${ARGN})
    if(NOT TARGET ${tool})
      return()
    endif()
    foreach(f ${ARG_FILES})
      if(NOT EXISTS "${_td}/${f}")
        return()
      endif()
    endforeach()
    string(REPLACE ";" "|" _args "${ARG_ARGS}")
    if(NOT ARG_EXPECT)
      set(ARG_EXPECT 0)
    endif()
    string(REPLACE ";" "," _expect "${ARG_EXPECT}")
    add_test(NAME ${test}
             COMMAND ${CMAKE_COMMAND} "-DTOOL=$<TARGET_FILE:${tool}>" "-DARGS=${_args}" "-DEXPECT=${_expect}" "-DREGEX=${ARG_REGEX}"
                     -P "${CMAKE_CURRENT_SOURCE_DIR}/RunSmoke.cmake"
             WORKING_DIRECTORY "${_td}")
    set_tests_properties(${test} PROPERTIES LABELS "cli;smoke" TIMEOUT 300)
  endfunction()

  # streameye
  mats_cli_smoke(cli_streameye_h264_json mats-streameye FILES es_h264.264 ARGS es_h264.264 --json REGEX "\"codec\": \"h264\"")
  mats_cli_smoke(cli_streameye_hevc_gop mats-streameye FILES es_hevc.265 ARGS es_hevc.265 --gop --csv "${_out}/hevc_pictures.csv"
                 REGEX "GOP list")
  mats_cli_smoke(cli_streameye_mpeg2 mats-streameye FILES es_mpeg2.m2v ARGS es_mpeg2.m2v --headers REGEX "mpeg2video")
  mats_cli_smoke(cli_streameye_av1_ivf mats-streameye FILES es_av1.ivf ARGS es_av1.ivf --json REGEX "\"codec\": \"av1\"")
  mats_cli_smoke(cli_streameye_av1_obu mats-streameye FILES es_av1.obu ARGS es_av1.obu --max-frames 10 REGEX "AV1")
  if(TARGET mats::mats_media)
    mats_cli_smoke(cli_streameye_ts mats-streameye FILES ts_multi.ts ARGS ts_multi.ts --json REGEX "\"pictures\": [1-9]")
    mats_cli_smoke(cli_streameye_mp4 mats-streameye FILES mp4_h264.mp4 ARGS mp4_h264.mp4 --json REGEX "\"pictures\": [1-9]")
    mats_cli_smoke(cli_streameye_mkv mats-streameye FILES mkv_hevc.mkv ARGS mkv_hevc.mkv --json REGEX "\"pictures\": [1-9]")
  endif()

  mats_cli_smoke(cli_streameye_missing_input mats-streameye ARGS does_not_exist.264 EXPECT 1 REGEX "not found")

  # vqe
  mats_cli_smoke(cli_vqe_yuv mats-vqe FILES yuv_ref_320x240_i420.yuv yuv_dist_320x240_i420.yuv
                 ARGS yuv_ref_320x240_i420.yuv yuv_dist_320x240_i420.yuv --size 320x240 --pix-fmt i420
                      --metrics psnr,ssim,mse --csv "${_out}/vqe.csv" --quiet
                 REGEX "APSNR \\(dB\\) +32\\.5")
  mats_cli_smoke(cli_vqe_identical_json mats-vqe FILES yuv_ref_320x240_i420.yuv
                 ARGS yuv_ref_320x240_i420.yuv yuv_ref_320x240_i420.yuv --size 320x240 --pix-fmt i420 --frames 5 --json --quiet
                 REGEX "\"identicalFrames\": 5")
  if(TARGET mats::mats_media)
    mats_cli_smoke(cli_vqe_mp4 mats-vqe FILES mp4_h264.mp4 ARGS mp4_h264.mp4 mp4_h264.mp4 --frames 5 --metrics psnr --quiet REGEX "PSNR")
  endif()

  # qc
  if(TARGET mats::mats_media)
    mats_cli_smoke(cli_qc_black_freeze mats-qc FILES qc_black_freeze.mp4
                   ARGS qc_black_freeze.mp4 --quiet --report-json "${_out}/qc_black_freeze.json"
                   REGEX "black")
    if(EXISTS "${CMAKE_SOURCE_DIR}/profiles/ott_vod_h264_1080p.json")
      mats_cli_smoke(cli_qc_profile mats-qc FILES mp4_h264.mp4
                     ARGS mp4_h264.mp4 --profile "${CMAKE_SOURCE_DIR}/profiles/ott_vod_h264_1080p.json" --quiet
                          --report-html "${_out}/qc_mp4.html" --report-csv "${_out}/qc_mp4.csv"
                     EXPECT 0 2 REGEX "Overall")
    endif()
  endif()
  mats_cli_smoke(cli_qc_wav mats-qc FILES audio_silence_gap.wav ARGS audio_silence_gap.wav --quiet REGEX "silence")
  mats_cli_smoke(cli_qc_list_profiles mats-qc ARGS --list-profiles "${CMAKE_SOURCE_DIR}/profiles" REGEX "json")

  # analyze
  mats_cli_smoke(cli_analyze_ts_json mats-analyze FILES ts_multi.ts ARGS ts_multi.ts --json --quiet REGEX "MATS Service One")
  mats_cli_smoke(cli_analyze_report mats-analyze FILES ts_multi.ts ARGS ts_multi.ts --quiet
                 REGEX "MATS Service Two.*ETR 290 \\(TR 101 290\\) summary: P1 0")
  mats_cli_smoke(cli_analyze_etr290 mats-analyze FILES ts_multi.ts ARGS ts_multi.ts --etr290 --csv-etr290 "${_out}/etr290.csv" --quiet
                 REGEX "ETR 290 occurrences")
  mats_cli_smoke(cli_analyze_index mats-analyze FILES ts_multi.ts ARGS ts_multi.ts --index --count 20 --quiet REGEX "PAT v0 sec 0/0")
  mats_cli_smoke(cli_analyze_details mats-analyze FILES ts_multi.ts ARGS ts_multi.ts --details 188 --quiet REGEX "transport_stream_id")
  mats_cli_smoke(cli_analyze_series_pcr mats-analyze FILES ts_multi.ts ARGS ts_multi.ts --series pcr --csv "${_out}/pcr.csv" --quiet
                 REGEX "series pcr PID 0x0[0-9A-F]+: [1-9][0-9]* samples")
  mats_cli_smoke(cli_analyze_ps mats-analyze FILES ps_mpeg2.mpg ARGS ps_mpeg2.mpg --quiet REGEX "Program stream summary.*0xE0")
  mats_cli_smoke(cli_analyze_missing_input mats-analyze ARGS does_not_exist.ts EXPECT 1 REGEX "not found")

  # monitor: a looped, PCR paced file input plus a loopback UDP input (ephemeral port) fed by the built-in
  # --self-test sender; the self-test checks received data, discovered services and /api/status of both HTTP servers.
  if(TARGET mats-monitor AND EXISTS "${_td}/ts_multi.ts")
    file(WRITE "${_out}/monitor_selftest.json" "{
  \"name\": \"MATS smoke test\",
  \"inputs\": [
    { \"id\": \"udp1\", \"name\": \"Loopback UDP\", \"url\": \"udp://127.0.0.1:0\", \"type\": \"UDP\" },
    { \"id\": \"file1\", \"name\": \"File loop\", \"url\": \"${_td}/ts_multi.ts\", \"options\": { \"loop\": true, \"pcr\": true } }
  ],
  \"snmp\": { \"enabled\": false },
  \"http\": { \"enabled\": true, \"port\": 0, \"bindAddress\": \"127.0.0.1\" },
  \"dashboard\": { \"enabled\": true, \"port\": 0, \"bindAddress\": \"127.0.0.1\", \"siteName\": \"smoke\" }
}
")
    mats_cli_smoke(cli_monitor_selftest mats-monitor FILES ts_multi.ts
                   ARGS --config "${_out}/monitor_selftest.json" --self-test ts_multi.ts --duration 4 --status-interval 1
                        --status-file "${_out}/monitor_status.json"
                   REGEX "self-test: PASS")
  endif()
  mats_cli_smoke(cli_monitor_check_config mats-monitor ARGS --config "${CMAKE_CURRENT_SOURCE_DIR}/monitor/example_config.json" --check-config
                 REGEX "configuration OK: 2 input")
endif()

# mats-st2110: ST 2110 / ST 2022-6/-7 / PTP analysis of pcap/pcapng or live UDP, and the test-pattern generator.
mats_add_cli(mats-st2110
  SOURCES mats-st2110/main.cpp common/CliArgs.h common/CliCommon.h
  DEPS mats::mats_core mats::mats_st2110)
