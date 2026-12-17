# mats_st2110: SMPTE ST 2110 / ST 2022-6 / ST 2022-7 / PTPv2 flow analysis (IP probe), pcap/pcapng and live UDP
# input, test-pattern generator. Depends on mats_core only (no Qt, no libpcap).
mats_add_library(mats_st2110
  SOURCES
    src/Packet.cpp
    src/PcapIo.cpp
    src/UdpIo.cpp
    src/Rtp.cpp
    src/Types.cpp
    src/Sdp.cpp
    src/Rfc4175.cpp
    src/Timing21.cpp
    src/FlowEvents.cpp
    src/VideoAnalyzer.cpp
    src/Audio30.cpp
    src/Anc40.cpp
    src/Jxs22.cpp
    src/Hbrmt.cpp
    src/Seamless7.cpp
    src/Ptp.cpp
    src/Classifier.cpp
    src/Analyzer.cpp
    src/Generator.cpp
  PUBLIC_DEPS mats::mats_core
)

mats_add_test(mats_st2110_tests
  SOURCES
    tests/test_io.cpp
    tests/test_sdp.cpp
    tests/test_video.cpp
    tests/test_timing.cpp
    tests/test_audio_anc.cpp
    tests/test_ptp.cpp
    tests/test_seamless.cpp
    tests/test_live.cpp
  DEPS mats::mats_st2110)
