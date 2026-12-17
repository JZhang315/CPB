// DvbSource: Linux DVB API v5 tuner input. Windows / other platforms compile a stub.
#include "mats/net/DvbSource.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "mats/core/Platform.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/net/MdiMeter.h"

#if defined(MATS_NET_HAVE_LINUX_DVB)
#  include <dirent.h>
#  include <fcntl.h>
#  include <poll.h>
#  include <sys/ioctl.h>
#  include <unistd.h>
#  include <linux/dvb/dmx.h>
#  include <linux/dvb/frontend.h>
#  include <chrono>
#  include <thread>
#endif

namespace mats {
namespace net {

namespace {

SourceOptions optionsFromUrl(const std::string& url, const SourceOptions& base) {
  SourceOptions o = base;
  ParsedUrl p;
  if (parseUrl(url, &p)) o.applyUrl(p);
  return o;
}

bool isSatellite(const std::string& delsys) { return delsys == "dvbs" || delsys == "dvbs2"; }

bool knownDeliverySystem(const std::string& d) {
  static const char* const kKnown[] = {"dvbt", "dvbt2", "dvbc", "dvbc2", "dvbs", "dvbs2", "atsc", "isdbt"};
  for (const char* k : kKnown)
    if (d == k) return true;
  return false;
}

int parseDigitsAfter(const std::string& s, const std::string& prefix, int def) {
  if (startsWith(toLower(s), prefix)) {
    std::string rest = s.substr(prefix.size());
    if (!rest.empty() && std::isdigit(static_cast<unsigned char>(rest[0]))) return std::atoi(rest.c_str());
  }
  return def;
}

// "0x1FFF" / "8191" -> value; false on garbage.
bool parseHexOrDecLocal(const std::string& text, int64_t* out) {
  std::string t = trim(text);
  if (t.empty()) return false;
  int base = 10;
  if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
    base = 16;
    t = t.substr(2);
  }
  char* end = nullptr;
  long long v = std::strtoll(t.c_str(), &end, base);
  if (!end || *end != '\0' || v < 0) return false;
  *out = static_cast<int64_t>(v);
  return true;
}

}  // namespace

// ---------------------------------------------------------------- DvbTuneParams

bool DvbTuneParams::fromUrl(const ParsedUrl& url, DvbTuneParams* out, std::string* error) {
  DvbTuneParams p;
  std::string host = toLower(url.host);
  if (!host.empty()) {
    if (startsWith(host, "adapter")) {
      p.adapter = parseDigitsAfter(host, "adapter", 0);
    } else if (std::isdigit(static_cast<unsigned char>(host[0]))) {
      p.adapter = std::atoi(host.c_str());
    } else {
      if (error) *error = "invalid DVB adapter '" + url.host + "' (use dvb://adapterN or dvb://N)";
      return false;
    }
  }
  if (url.path.size() > 1) {
    std::string fe = url.path.substr(1);
    if (startsWith(toLower(fe), "frontend")) fe = fe.substr(8);
    if (!fe.empty() && std::isdigit(static_cast<unsigned char>(fe[0]))) p.frontend = std::atoi(fe.c_str());
  }
  p.frontend = url.paramInt("frontend", p.frontend);
  p.demux = url.paramInt("demux", p.frontend);
  p.deliverySystem = toLower(url.param("delsys", url.param("system", p.deliverySystem)));
  std::replace(p.deliverySystem.begin(), p.deliverySystem.end(), '-', ' ');
  p.deliverySystem.erase(std::remove(p.deliverySystem.begin(), p.deliverySystem.end(), ' '), p.deliverySystem.end());
  if (!knownDeliverySystem(p.deliverySystem)) {
    if (error) *error = "unknown delivery system '" + p.deliverySystem + "'";
    return false;
  }
  bool sat = isSatellite(p.deliverySystem);
  double freq = url.paramDouble("freq", url.paramDouble("frequency", 0.0));
  if (freq <= 0) {
    if (error) *error = "missing freq= parameter";
    return false;
  }
  if (freq < 10000.0) p.frequencyHz = int64_t(freq * 1e6 + 0.5);          // MHz
  else if (sat && freq < 100000000.0) p.frequencyHz = int64_t(freq * 1000.0 + 0.5);  // kHz (satellite)
  else p.frequencyHz = int64_t(freq + 0.5);                                 // Hz
  double bw = url.paramDouble("bw", url.paramDouble("bandwidth", 0.0));
  if (bw > 0) p.bandwidthHz = bw <= 10.0 ? int(bw * 1e6 + 0.5) : int(bw + 0.5);
  if (url.hasParam("sr")) p.symbolRate = int(url.paramInt64("sr", p.symbolRate));
  if (url.hasParam("symbolrate")) p.symbolRate = int(url.paramInt64("symbolrate", p.symbolRate));
  p.modulation = toLower(url.param("mod", url.param("modulation", p.modulation)));
  p.inversion = toLower(url.param("inv", url.param("inversion", p.inversion)));
  p.fec = toLower(url.param("fec", p.fec));
  p.polarization = toLower(url.param("pol", url.param("polarization", p.polarization)));
  if (!p.polarization.empty()) p.polarization = p.polarization.substr(0, 1);
  p.plpId = url.paramInt("plp", url.paramInt("plpid", p.plpId));
  auto lnbKhz = [&](const char* key, int def) {
    if (!url.hasParam(key)) return def;
    double v = url.paramDouble(key, double(def));
    if (v < 100000.0) v *= 1000.0;  // MHz given
    return int(v + 0.5);
  };
  p.lnbLowKhz = lnbKhz("lnblow", p.lnbLowKhz);
  p.lnbHighKhz = lnbKhz("lnbhigh", p.lnbHighKhz);
  p.lnbSwitchKhz = lnbKhz("lnbswitch", p.lnbSwitchKhz);
  p.diseqcPort = url.paramInt("diseqc", p.diseqcPort);
  p.lockTimeoutMs = url.paramInt("locktimeout", p.lockTimeoutMs);
  p.statsIntervalMs = url.paramInt("statsinterval", p.statsIntervalMs);
  if (p.statsIntervalMs < 100) p.statsIntervalMs = 100;
  p.pids.clear();
  if (url.hasParam("pid")) {
    for (const std::string& t : split(url.param("pid"), ',')) {
      int64_t v = 0;
      if (parseHexOrDecLocal(t, &v)) p.pids.push_back(int(v));
    }
  }
  p.fullTs = p.pids.empty();
  *out = p;
  return true;
}

std::string DvbTuneParams::describe() const {
  std::string sys = toUpper(deliverySystem);
  if (sys.size() >= 4 && sys.compare(0, 3, "DVB") == 0) sys = "DVB-" + sys.substr(3);
  std::string d = sys + strf(" %.3f MHz", double(frequencyHz) / 1e6);
  if (deliverySystem == "dvbt" || deliverySystem == "dvbt2" || deliverySystem == "dvbc2" || deliverySystem == "isdbt")
    d += strf(" BW %.1f MHz", double(bandwidthHz) / 1e6);
  if (deliverySystem == "dvbc" || isSatellite(deliverySystem)) d += strf(" SR %d", symbolRate);
  if (isSatellite(deliverySystem)) d += " pol " + toUpper(polarization);
  if (modulation != "auto") d += " " + toUpper(modulation);
  if (plpId >= 0) d += strf(" PLP %d", plpId);
  d += strf(" (adapter%d/frontend%d)", adapter, frontend);
  return d;
}

// ================================================================ Linux implementation
#if defined(MATS_NET_HAVE_LINUX_DVB)

namespace {

uint32_t modulationFor(const std::string& m, const std::string& delsys) {
  if (m == "qpsk") return QPSK;
  if (m == "8psk" || m == "psk8") return PSK_8;
  if (m == "16apsk" || m == "apsk16") return APSK_16;
  if (m == "32apsk" || m == "apsk32") return APSK_32;
  if (m == "qam16" || m == "16qam") return QAM_16;
  if (m == "qam32" || m == "32qam") return QAM_32;
  if (m == "qam64" || m == "64qam") return QAM_64;
  if (m == "qam128" || m == "128qam") return QAM_128;
  if (m == "qam256" || m == "256qam") return QAM_256;
  if (m == "vsb8" || m == "8vsb") return VSB_8;
  if (m == "vsb16" || m == "16vsb") return VSB_16;
  if (m == "dqpsk") return DQPSK;
  // auto
  if (delsys == "dvbs") return QPSK;
  if (delsys == "dvbs2") return QPSK;
  if (delsys == "atsc") return VSB_8;
  return QAM_AUTO;
}

uint32_t fecFor(const std::string& f) {
  if (f == "1/2") return FEC_1_2;
  if (f == "2/3") return FEC_2_3;
  if (f == "3/4") return FEC_3_4;
  if (f == "4/5") return FEC_4_5;
  if (f == "5/6") return FEC_5_6;
  if (f == "6/7") return FEC_6_7;
  if (f == "7/8") return FEC_7_8;
  if (f == "8/9") return FEC_8_9;
  if (f == "9/10") return FEC_9_10;
  if (f == "3/5") return FEC_3_5;
  if (f == "none") return FEC_NONE;
  return FEC_AUTO;
}

uint32_t inversionFor(const std::string& i) {
  if (i == "on" || i == "1") return INVERSION_ON;
  if (i == "off" || i == "0") return INVERSION_OFF;
  return INVERSION_AUTO;
}

bool deliverySystemFor(const std::string& d, fe_delivery_system* out) {
  if (d == "dvbt") *out = SYS_DVBT;
  else if (d == "dvbt2") *out = SYS_DVBT2;
  else if (d == "dvbc") *out = SYS_DVBC_ANNEX_A;
  else if (d == "dvbc2") *out = SYS_DVBC2;
  else if (d == "dvbs") *out = SYS_DVBS;
  else if (d == "dvbs2") *out = SYS_DVBS2;
  else if (d == "atsc") *out = SYS_ATSC;
  else if (d == "isdbt") *out = SYS_ISDBT;
  else return false;
  return true;
}

std::string statusBits(unsigned st) {
  std::string s;
  if (st & FE_HAS_SIGNAL) s += "SIGNAL ";
  if (st & FE_HAS_CARRIER) s += "CARRIER ";
  if (st & FE_HAS_VITERBI) s += "VITERBI ";
  if (st & FE_HAS_SYNC) s += "SYNC ";
  if (st & FE_HAS_LOCK) s += "LOCK ";
  if (st & FE_TIMEDOUT) s += "TIMEDOUT ";
  if (s.empty()) s = "none ";
  s.pop_back();
  return s;
}

}  // namespace

struct DvbSource::Impl {
  DvbTuneParams params;
  std::string paramError;
  QosStats qos;
  mutable std::mutex mutex;
  int feFd = -1;
  std::vector<int> dmxFds;
  int dvrFd = -1;
  int64_t lastStatsMono = 0;
  bool lastLock = false;
  bool everLocked = false;
  std::vector<uint8_t> carry;
  TsCcTracker cc;
  std::string feName;
  RateCounter rate{1.0};
  std::atomic<bool> interrupted{false};

  void closeAll() {
    for (int fd : dmxFds)
      if (fd >= 0) ::close(fd);
    dmxFds.clear();
    if (dvrFd >= 0) ::close(dvrFd);
    dvrFd = -1;
    if (feFd >= 0) ::close(feFd);
    feFd = -1;
    carry.clear();
  }

  Status readStatus(unsigned* st) const {
    fe_status_t s = fe_status_t(0);
    if (ioctl(feFd, FE_READ_STATUS, &s) < 0) return Status::Error("FE_READ_STATUS failed: " + std::string(strerror(errno)));
    *st = unsigned(s);
    return Status::Ok();
  }

  Status tune(const std::atomic<bool>* stopFlag) {
    fe_delivery_system sys;
    if (!deliverySystemFor(params.deliverySystem, &sys)) return Status::Error("unsupported delivery system");
    std::vector<dtv_property> props;
    auto add = [&](uint32_t cmd, uint32_t data) {
      dtv_property p;
      std::memset(&p, 0, sizeof(p));
      p.cmd = cmd;
      p.u.data = data;
      props.push_back(p);
    };
    add(DTV_CLEAR, 0);
    add(DTV_DELIVERY_SYSTEM, uint32_t(sys));
    bool sat = isSatellite(params.deliverySystem);
    if (sat) {
      int64_t freqKhz = params.frequencyHz / 1000;
      bool hi = freqKhz >= params.lnbSwitchKhz;
      int64_t ifKhz = hi ? freqKhz - params.lnbHighKhz : freqKhz - params.lnbLowKhz;
      if (ifKhz < 0) ifKhz = -ifKhz;
      bool horizontal = params.polarization == "h" || params.polarization == "l";
      fe_sec_voltage_t voltage = horizontal ? SEC_VOLTAGE_18 : SEC_VOLTAGE_13;
      if (ioctl(feFd, FE_SET_TONE, SEC_TONE_OFF) < 0) return Status::Error("FE_SET_TONE failed: " + std::string(strerror(errno)));
      if (ioctl(feFd, FE_SET_VOLTAGE, voltage) < 0) return Status::Error("FE_SET_VOLTAGE failed: " + std::string(strerror(errno)));
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
      if (params.diseqcPort >= 0) {
        dvb_diseqc_master_cmd cmd;
        std::memset(&cmd, 0, sizeof(cmd));
        cmd.msg[0] = 0xE0;
        cmd.msg[1] = 0x10;
        cmd.msg[2] = 0x38;
        cmd.msg[3] = uint8_t(0xF0 | ((params.diseqcPort & 3) << 2) | (hi ? 1 : 0) | (horizontal ? 2 : 0));
        cmd.msg_len = 4;
        if (ioctl(feFd, FE_DISEQC_SEND_MASTER_CMD, &cmd) < 0)
          return Status::Error("FE_DISEQC_SEND_MASTER_CMD failed: " + std::string(strerror(errno)));
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        fe_sec_mini_cmd_t burst = (params.diseqcPort & 1) ? SEC_MINI_B : SEC_MINI_A;
        ioctl(feFd, FE_DISEQC_SEND_BURST, burst);
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
      }
      if (ioctl(feFd, FE_SET_TONE, hi ? SEC_TONE_ON : SEC_TONE_OFF) < 0)
        return Status::Error("FE_SET_TONE failed: " + std::string(strerror(errno)));
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
      add(DTV_FREQUENCY, uint32_t(ifKhz));
      add(DTV_SYMBOL_RATE, uint32_t(params.symbolRate));
      add(DTV_INNER_FEC, fecFor(params.fec));
      add(DTV_MODULATION, modulationFor(params.modulation, params.deliverySystem));
      add(DTV_INVERSION, inversionFor(params.inversion));
      if (sys == SYS_DVBS2) {
        add(DTV_ROLLOFF, ROLLOFF_AUTO);
        add(DTV_PILOT, PILOT_AUTO);
        if (params.plpId >= 0) add(DTV_STREAM_ID, uint32_t(params.plpId));
      }
    } else if (sys == SYS_DVBT || sys == SYS_DVBT2) {
      add(DTV_FREQUENCY, uint32_t(params.frequencyHz));
      add(DTV_BANDWIDTH_HZ, uint32_t(params.bandwidthHz));
      add(DTV_INVERSION, inversionFor(params.inversion));
      add(DTV_CODE_RATE_HP, FEC_AUTO);
      add(DTV_CODE_RATE_LP, FEC_AUTO);
      add(DTV_MODULATION, modulationFor(params.modulation, params.deliverySystem));
      add(DTV_TRANSMISSION_MODE, TRANSMISSION_MODE_AUTO);
      add(DTV_GUARD_INTERVAL, GUARD_INTERVAL_AUTO);
      add(DTV_HIERARCHY, HIERARCHY_AUTO);
      if (sys == SYS_DVBT2 && params.plpId >= 0) add(DTV_STREAM_ID, uint32_t(params.plpId));
    } else if (sys == SYS_DVBC_ANNEX_A) {
      add(DTV_FREQUENCY, uint32_t(params.frequencyHz));
      add(DTV_SYMBOL_RATE, uint32_t(params.symbolRate));
      add(DTV_INNER_FEC, fecFor(params.fec));
      add(DTV_MODULATION, modulationFor(params.modulation, params.deliverySystem));
      add(DTV_INVERSION, inversionFor(params.inversion));
    } else if (sys == SYS_DVBC2) {
      add(DTV_FREQUENCY, uint32_t(params.frequencyHz));
      add(DTV_BANDWIDTH_HZ, uint32_t(params.bandwidthHz));
      add(DTV_INVERSION, inversionFor(params.inversion));
      if (params.plpId >= 0) add(DTV_STREAM_ID, uint32_t(params.plpId));
    } else if (sys == SYS_ATSC) {
      add(DTV_FREQUENCY, uint32_t(params.frequencyHz));
      add(DTV_MODULATION, modulationFor(params.modulation, params.deliverySystem));
      add(DTV_INVERSION, inversionFor(params.inversion));
    } else {  // ISDB-T
      add(DTV_FREQUENCY, uint32_t(params.frequencyHz));
      add(DTV_BANDWIDTH_HZ, uint32_t(params.bandwidthHz));
      add(DTV_INVERSION, inversionFor(params.inversion));
    }
    add(DTV_TUNE, 0);
    dtv_properties dp;
    std::memset(&dp, 0, sizeof(dp));
    dp.num = uint32_t(props.size());
    dp.props = props.data();
    if (ioctl(feFd, FE_SET_PROPERTY, &dp) < 0) return Status::Error("FE_SET_PROPERTY failed: " + std::string(strerror(errno)));
    // wait for lock
    int64_t deadline = nowMonotonicNs() + int64_t(params.lockTimeoutMs) * 1000000LL;
    unsigned st = 0;
    while (true) {
      Status s = readStatus(&st);
      if (!s.ok()) return s;
      if (st & FE_HAS_LOCK) break;
      if (stopFlag && stopFlag->load()) return Status::Error("interrupted while waiting for lock");
      if (nowMonotonicNs() >= deadline)
        return Status::Error("no lock after " + std::to_string(params.lockTimeoutMs) + " ms (status: " + statusBits(st) + ")");
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return Status::Ok();
  }

  Status openDemux() {
    std::string dmxPath = strf("/dev/dvb/adapter%d/demux%d", params.adapter, params.demux);
    std::string dvrPath = strf("/dev/dvb/adapter%d/dvr%d", params.adapter, params.demux);
    std::vector<int> pids = params.pids;
    if (pids.empty()) pids.push_back(0x2000);
    for (int pid : pids) {
      int fd = ::open(dmxPath.c_str(), O_RDWR | O_NONBLOCK);
      if (fd < 0) return Status::Error("cannot open " + dmxPath + ": " + std::string(strerror(errno)));
      dmxFds.push_back(fd);
      ioctl(fd, DMX_SET_BUFFER_SIZE, static_cast<unsigned long>(8u << 20));
      dmx_pes_filter_params f;
      std::memset(&f, 0, sizeof(f));
      f.pid = uint16_t(pid);
      f.input = DMX_IN_FRONTEND;
      f.output = DMX_OUT_TS_TAP;
      f.pes_type = DMX_PES_OTHER;
      f.flags = DMX_IMMEDIATE_START;
      if (ioctl(fd, DMX_SET_PES_FILTER, &f) < 0)
        return Status::Error(strf("DMX_SET_PES_FILTER(pid 0x%04X) failed: ", pid) + std::string(strerror(errno)));
    }
    dvrFd = ::open(dvrPath.c_str(), O_RDONLY | O_NONBLOCK);
    if (dvrFd < 0) return Status::Error("cannot open " + dvrPath + ": " + std::string(strerror(errno)));
    return Status::Ok();
  }

  // Reads DTV_STAT_* (fallback FE_READ_*) into qos.dvb; returns lock state.
  Status updateStats(DvbSignalStats* out) {
    DvbSignalStats s;
    s.deliverySystem = params.deliverySystem;
    s.strengthDbm = std::nan("");
    s.snrDb = std::nan("");
    unsigned st = 0;
    Status rs = readStatus(&st);
    if (!rs.ok()) return rs;
    s.statusFlags = st;
    s.hasSignal = (st & FE_HAS_SIGNAL) != 0;
    s.hasCarrier = (st & FE_HAS_CARRIER) != 0;
    s.hasViterbi = (st & FE_HAS_VITERBI) != 0;
    s.hasSync = (st & FE_HAS_SYNC) != 0;
    s.lock = (st & FE_HAS_LOCK) != 0;

    dtv_property props[5];
    std::memset(props, 0, sizeof(props));
    props[0].cmd = DTV_STAT_SIGNAL_STRENGTH;
    props[1].cmd = DTV_STAT_CNR;
    props[2].cmd = DTV_STAT_PRE_ERROR_BIT_COUNT;
    props[3].cmd = DTV_STAT_PRE_TOTAL_BIT_COUNT;
    props[4].cmd = DTV_STAT_ERROR_BLOCK_COUNT;
    dtv_properties dp;
    std::memset(&dp, 0, sizeof(dp));
    dp.num = 5;
    dp.props = props;
    bool haveStrength = false, haveSnr = false, haveBer = false, haveUcb = false;
    if (ioctl(feFd, FE_GET_PROPERTY, &dp) == 0) {
      if (props[0].u.st.len > 0) {
        const dtv_stats& v = props[0].u.st.stat[0];
        if (v.scale == FE_SCALE_DECIBEL) {
          s.strengthDbm = double(v.svalue) / 1000.0;
          haveStrength = true;
        } else if (v.scale == FE_SCALE_RELATIVE) {
          s.strengthPercent = double(v.uvalue) * 100.0 / 65535.0;
          haveStrength = true;
        }
      }
      if (props[1].u.st.len > 0) {
        const dtv_stats& v = props[1].u.st.stat[0];
        if (v.scale == FE_SCALE_DECIBEL) {
          s.snrDb = double(v.svalue) / 1000.0;
          haveSnr = true;
        } else if (v.scale == FE_SCALE_RELATIVE) {
          haveSnr = true;  // relative SNR has no dB meaning; left NaN
        }
      }
      if (props[2].u.st.len > 0 && props[3].u.st.len > 0) {
        const dtv_stats& e = props[2].u.st.stat[0];
        const dtv_stats& t = props[3].u.st.stat[0];
        if (e.scale == FE_SCALE_COUNTER && t.scale == FE_SCALE_COUNTER && t.uvalue > 0) {
          s.ber = double(e.uvalue) / double(t.uvalue);
          haveBer = true;
        }
      }
      if (props[4].u.st.len > 0) {
        const dtv_stats& v = props[4].u.st.stat[0];
        if (v.scale == FE_SCALE_COUNTER) {
          s.uncorrectedBlocks = int64_t(v.uvalue);
          haveUcb = true;
        }
      }
    }
    if (!haveStrength) {
      uint16_t v = 0;
      if (ioctl(feFd, FE_READ_SIGNAL_STRENGTH, &v) == 0) s.strengthPercent = double(v) * 100.0 / 65535.0;
    }
    if (!haveSnr) {
      uint16_t v = 0;
      if (ioctl(feFd, FE_READ_SNR, &v) == 0 && v > 0) {
        // legacy drivers report either relative 0..65535 or dB*10; values below 1000 are treated as dB*10
        if (v < 1000) s.snrDb = double(v) / 10.0;
      }
    }
    if (!haveBer) {
      uint32_t v = 0;
      if (ioctl(feFd, FE_READ_BER, &v) == 0) s.ber = double(v) / 1e9;  // legacy: approximate scaling
    }
    if (!haveUcb) {
      uint32_t v = 0;
      if (ioctl(feFd, FE_READ_UNCORRECTED_BLOCKS, &v) == 0) s.uncorrectedBlocks = int64_t(v);
    }
    *out = s;
    return Status::Ok();
  }
};

DvbSource::DvbSource(const std::string& url, const SourceOptions& options)
    : InputSource(url, optionsFromUrl(url, options)), impl_(new Impl) {
  ParsedUrl p;
  if (parseUrl(url, &p)) {
    std::string err;
    if (!DvbTuneParams::fromUrl(p, &impl_->params, &err)) impl_->paramError = err;
  } else {
    impl_->paramError = "invalid DVB URL";
  }
  impl_->qos.dvb.deliverySystem = impl_->params.deliverySystem;
  impl_->qos.dvb.strengthDbm = std::nan("");
  impl_->qos.dvb.snrDb = std::nan("");
}

DvbSource::~DvbSource() { DvbSource::close(); }

bool DvbSource::available() { return true; }

std::vector<std::string> DvbSource::listAdapters() {
  std::vector<std::string> out;
  DIR* d = opendir("/dev/dvb");
  if (!d) return out;
  while (dirent* e = readdir(d)) {
    std::string n = e->d_name;
    if (startsWith(n, "adapter")) out.push_back(n);
  }
  closedir(d);
  std::sort(out.begin(), out.end());
  return out;
}

const DvbTuneParams& DvbSource::params() const { return impl_->params; }

DvbSignalStats DvbSource::signalStats() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->qos.dvb;
}

const QosStats* DvbSource::qos() const { return &impl_->qos; }

QosStats DvbSource::qosSnapshot() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  QosStats q = impl_->qos;
  InputStats s = stats();
  q.bitrateBps = s.bitrateBps;
  q.bitrateAvgBps = s.bitrateAvgBps;
  return q;
}

Status DvbSource::updateSignalStats() {
  Impl& d = *impl_;
  if (d.feFd < 0) return Status::Error("DVB frontend not open");
  DvbSignalStats s;
  Status st = d.updateStats(&s);
  if (!st.ok()) return st;
  bool wasLocked;
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    wasLocked = d.lastLock;
    d.lastLock = s.lock;
    d.qos.dvb = s;
  }
  if (s.lock && !wasLocked) {
    Json det = s.toJson();
    emitEvent(Severity::Info, "dvb_locked", "frontend locked: " + d.params.describe(), det);
    d.everLocked = true;
  } else if (!s.lock && wasLocked) {
    Json det = s.toJson();
    emitEvent(Severity::Error, "dvb_lock_lost", "frontend lost lock (" + statusBits(s.statusFlags) + ")", det);
    std::lock_guard<std::mutex> lock(d.mutex);
    ++d.qos.inputLossCount;
    d.qos.inputLost = true;
    d.qos.lastLossWallNs = nowWallNs();
  }
  if (s.lock) {
    std::lock_guard<std::mutex> lock(d.mutex);
    d.qos.inputLost = false;
  }
  d.lastStatsMono = nowMonotonicNs();
  return Status::Ok();
}

Status DvbSource::open() {
  close();
  Impl& d = *impl_;
  d.interrupted = false;
  if (!d.paramError.empty()) return fail("invalid DVB URL: " + d.paramError);
  std::string fePath = strf("/dev/dvb/adapter%d/frontend%d", d.params.adapter, d.params.frontend);
  d.feFd = ::open(fePath.c_str(), O_RDWR | O_NONBLOCK);
  if (d.feFd < 0) return fail("cannot open " + fePath + ": " + std::string(strerror(errno)));
  dvb_frontend_info info;
  std::memset(&info, 0, sizeof(info));
  if (ioctl(d.feFd, FE_GET_INFO, &info) == 0) {
    std::lock_guard<std::mutex> lock(d.mutex);
    d.feName = info.name;
  }
  Status s = d.tune(&d.interrupted);
  if (!s.ok()) {
    d.closeAll();
    return fail("DVB tune failed (" + d.params.describe() + "): " + s.message());
  }
  s = d.openDemux();
  if (!s.ok()) {
    d.closeAll();
    return fail(s.message());
  }
  d.cc.reset();
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    d.qos = QosStats();
    d.qos.dvb.deliverySystem = d.params.deliverySystem;
    d.qos.dvb.strengthDbm = std::nan("");
    d.qos.dvb.snrDb = std::nan("");
    d.lastLock = false;
  }
  markOpened();
  updateSignalStats();  // emits dvb_locked
  return Status::Ok();
}

void DvbSource::close() {
  impl_->closeAll();
  markClosed();
}

void DvbSource::interrupt() {
  InputSource::interrupt();
  impl_->interrupted = true;
}

Status DvbSource::read(DataChunk* chunk, int timeoutMs) {
  if (!chunk) return Status::Error("null chunk");
  chunk->clear();
  Impl& d = *impl_;
  if (d.dvrFd < 0) return Status::Error("DVB source not open");
  if (interruptRequested()) return Status::Ok();
  int64_t now = nowMonotonicNs();
  if (now - d.lastStatsMono >= int64_t(d.params.statsIntervalMs) * 1000000LL) updateSignalStats();
  pollfd pfd;
  pfd.fd = d.dvrFd;
  pfd.events = POLLIN;
  pfd.revents = 0;
  int rc = ::poll(&pfd, 1, timeoutMs < 0 ? 0 : timeoutMs);
  if (rc < 0) {
    if (errno == EINTR) return Status::Ok();
    return fail("poll(dvr) failed: " + std::string(strerror(errno)));
  }
  if (rc == 0) return Status::Ok();
  size_t want = options_.chunkSize ? options_.chunkSize : 65536;
  want = std::max<size_t>(188, (want / 188) * 188);
  std::vector<uint8_t> buf(want + d.carry.size());
  if (!d.carry.empty()) std::memcpy(buf.data(), d.carry.data(), d.carry.size());
  ssize_t n = ::read(d.dvrFd, buf.data() + d.carry.size(), want);
  if (n < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return Status::Ok();
    if (errno == EOVERFLOW) {
      std::lock_guard<std::mutex> lock(d.mutex);
      ++d.qos.inputLossCount;
      return Status::Ok();  // demux buffer overflow: data lost, keep going
    }
    return fail("read(dvr) failed: " + std::string(strerror(errno)));
  }
  if (n == 0) return Status::Ok();
  size_t total = d.carry.size() + size_t(n);
  d.carry.clear();
  // resync on the first sync byte
  size_t start = 0;
  while (start < total && buf[start] != 0x47) ++start;
  size_t aligned = ((total - start) / 188) * 188;
  if (aligned == 0) {
    d.carry.assign(buf.begin() + std::ptrdiff_t(start), buf.begin() + std::ptrdiff_t(total));
    return Status::Ok();
  }
  size_t rest = total - start - aligned;
  if (rest) d.carry.assign(buf.begin() + std::ptrdiff_t(start + aligned), buf.begin() + std::ptrdiff_t(total));
  chunk->data.assign(buf.begin() + std::ptrdiff_t(start), buf.begin() + std::ptrdiff_t(start + aligned));
  chunk->hint = ContentHint::TS;
  chunk->uri = url();
  TsCcTracker::Result cr = d.cc.feed(chunk->data.data(), chunk->data.size());
  int64_t mono = nowMonotonicNs();
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    d.qos.tsPackets += uint64_t(cr.packets);
    d.qos.ccErrors += uint64_t(cr.ccErrors);
    ++d.qos.datagrams;
  }
  stampChunk(chunk, mono, nowWallNs());
  return Status::Ok();
}

std::string DvbSource::description() const {
  std::string d = "DVB " + impl_->params.describe();
  std::lock_guard<std::mutex> lock(impl_->mutex);
  if (!impl_->feName.empty()) d += " [" + impl_->feName + "]";
  return d;
}

#else  // ================================================================ non-Linux stub

struct DvbSource::Impl {
  DvbTuneParams params;
  std::string paramError;
  QosStats qos;
  mutable std::mutex mutex;
};

DvbSource::DvbSource(const std::string& url, const SourceOptions& options)
    : InputSource(url, optionsFromUrl(url, options)), impl_(new Impl) {
  ParsedUrl p;
  if (parseUrl(url, &p)) {
    std::string err;
    if (!DvbTuneParams::fromUrl(p, &impl_->params, &err)) impl_->paramError = err;
  }
  impl_->qos.dvb.deliverySystem = impl_->params.deliverySystem;
  impl_->qos.dvb.strengthDbm = std::nan("");
  impl_->qos.dvb.snrDb = std::nan("");
}

DvbSource::~DvbSource() { DvbSource::close(); }
bool DvbSource::available() { return false; }
std::vector<std::string> DvbSource::listAdapters() { return {}; }
const DvbTuneParams& DvbSource::params() const { return impl_->params; }
DvbSignalStats DvbSource::signalStats() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->qos.dvb;
}
const QosStats* DvbSource::qos() const { return &impl_->qos; }
QosStats DvbSource::qosSnapshot() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->qos;
}
Status DvbSource::updateSignalStats() { return Status::Error("DVB tuner input is not available on this platform"); }
Status DvbSource::open() {
#if MATS_PLATFORM_WINDOWS
  return fail("DVB tuner input is not implemented on Windows (BDA) yet");
#else
  return fail("DVB tuner input is not available on this platform (Linux DVB API headers missing)");
#endif
}
void DvbSource::close() { markClosed(); }
void DvbSource::interrupt() { InputSource::interrupt(); }
Status DvbSource::read(DataChunk* chunk, int) {
  if (chunk) chunk->clear();
  return Status::Error("DVB tuner input is not available on this platform");
}
std::string DvbSource::description() const { return "DVB " + impl_->params.describe() + " (not available)"; }

#endif

}  // namespace net
}  // namespace mats
