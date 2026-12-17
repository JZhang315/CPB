// DVB tuner input: Linux DVB API v5 (frontend tuning, full TS via demux TS tap + dvr device, DTV_STAT_*
// signal statistics). On Windows a stub returning a clear "not implemented" Status is compiled.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "mats/net/InputSource.h"

namespace mats {
namespace net {

struct DvbTuneParams {
  int adapter = 0;
  int frontend = 0;              // "frontend="
  int demux = 0;                 // "demux=" (demux/dvr device index, defaults to frontend)
  std::string deliverySystem = "dvbt";  // "delsys=dvbt|dvbt2|dvbc|dvbc2|dvbs|dvbs2|atsc|isdbt"
  int64_t frequencyHz = 0;       // "freq=" Hz for T/C/ATSC; kHz or Hz for S (values < 100000000 are kHz)
  int bandwidthHz = 8000000;     // "bw=" MHz (8/7/6/5/1.7/10) or Hz
  int symbolRate = 27500000;     // "sr=" symbols/s (C/S)
  std::string modulation = "auto";  // "mod=qpsk|8psk|qam16|qam64|qam256|auto"
  std::string inversion = "auto";   // "inv=on|off|auto"
  std::string fec = "auto";      // "fec=1/2|2/3|3/4|5/6|7/8|auto"
  std::string polarization = "h";   // "pol=h|v|l|r" (DVB-S)
  int plpId = -1;                // "plp=" DVB-T2/C2 PLP id (DTV_STREAM_ID), -1 = auto
  int lnbLowKhz = 9750000;       // "lnblow=" universal LNB low band LOF (kHz)
  int lnbHighKhz = 10600000;     // "lnbhigh="
  int lnbSwitchKhz = 11700000;   // "lnbswitch="
  int diseqcPort = -1;           // "diseqc=0..3" committed switch port (-1 = none)
  int lockTimeoutMs = 5000;      // "locktimeout="
  int statsIntervalMs = 500;     // "statsinterval=" signal statistics polling
  bool fullTs = true;            // "pid=" comma list limits the demux filter; default full TS (0x2000)
  std::vector<int> pids;

  // dvb://adapter0?frontend=0&delsys=dvbt2&freq=474000000&bw=8&plp=0 ; dvb://0/0?... also accepted.
  static bool fromUrl(const ParsedUrl& url, DvbTuneParams* out, std::string* error = nullptr);
  std::string describe() const;
};

class DvbSource : public InputSource {
 public:
  explicit DvbSource(const std::string& url, const SourceOptions& options = SourceOptions());
  ~DvbSource() override;

  Status open() override;
  void close() override;
  void interrupt() override;
  Status read(DataChunk* chunk, int timeoutMs) override;
  std::string description() const override;
  const QosStats* qos() const override;
  QosStats qosSnapshot() const override;
  bool isNetwork() const override { return false; }
  bool isLive() const override { return true; }

  const DvbTuneParams& params() const;
  DvbSignalStats signalStats() const;  // thread-safe copy
  // Re-reads frontend status/statistics now (normally polled from read()).
  Status updateSignalStats();

  static bool available();  // true on Linux builds with the DVB API headers
  // Enumerates /dev/dvb/adapterN (Linux); empty elsewhere.
  static std::vector<std::string> listAdapters();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace net
}  // namespace mats
