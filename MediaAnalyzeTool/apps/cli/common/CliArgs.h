// Minimal command line argument parser shared by the MATS CLI tools (header-only, no dependencies).
#pragma once
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace mats {
namespace cli {

struct OptionSpec {
  std::string longName;   // "output"
  char shortName = 0;     // 'o'
  std::string valueName;  // "" for flags
  std::string help;
  std::string defaultValue;
};

class Args {
 public:
  Args(std::string program, std::string description) : program_(std::move(program)), description_(std::move(description)) {}

  void flag(const std::string& longName, char shortName, const std::string& help) {
    specs_.push_back({longName, shortName, "", help, ""});
  }
  void option(const std::string& longName, char shortName, const std::string& valueName, const std::string& help,
              const std::string& def = "") {
    specs_.push_back({longName, shortName, valueName, help, def});
    if (!def.empty()) values_[longName] = def;
  }
  void positional(const std::string& name, const std::string& help, bool required = true) {
    positionals_.push_back({name, help, required});
  }

  // Returns false (after printing usage) when parsing fails or --help was requested.
  bool parse(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
      std::string a = argv[i];
      if (a == "--") {
        for (++i; i < argc; ++i) positionalValues_.push_back(argv[i]);
        break;
      }
      if (a == "-h" || a == "--help") {
        usage();
        return false;
      }
      if (a.size() > 2 && a[0] == '-' && a[1] == '-') {
        std::string name = a.substr(2), value;
        size_t eq = name.find('=');
        bool hasValue = false;
        if (eq != std::string::npos) {
          value = name.substr(eq + 1);
          name = name.substr(0, eq);
          hasValue = true;
        }
        const OptionSpec* spec = findLong(name);
        if (!spec) return error("unknown option --" + name);
        if (spec->valueName.empty()) {
          values_[spec->longName] = "1";
        } else {
          if (!hasValue) {
            if (i + 1 >= argc) return error("option --" + name + " needs a value");
            value = argv[++i];
          }
          values_[spec->longName] = value;
        }
      } else if (a.size() >= 2 && a[0] == '-' && a != "-") {
        for (size_t k = 1; k < a.size(); ++k) {
          const OptionSpec* spec = findShort(a[k]);
          if (!spec) return error(std::string("unknown option -") + a[k]);
          if (spec->valueName.empty()) {
            values_[spec->longName] = "1";
          } else {
            std::string value;
            if (k + 1 < a.size()) value = a.substr(k + 1);
            else {
              if (i + 1 >= argc) return error(std::string("option -") + a[k] + " needs a value");
              value = argv[++i];
            }
            values_[spec->longName] = value;
            break;
          }
        }
      } else {
        positionalValues_.push_back(a);
      }
    }
    size_t required = 0;
    for (const auto& p : positionals_) required += p.required ? 1 : 0;
    if (positionalValues_.size() < required) return error("missing required argument(s)");
    return true;
  }

  bool has(const std::string& name) const { return values_.count(name) != 0; }
  std::string get(const std::string& name, const std::string& def = "") const {
    auto it = values_.find(name);
    return it == values_.end() ? def : it->second;
  }
  int getInt(const std::string& name, int def = 0) const {
    auto it = values_.find(name);
    return it == values_.end() ? def : std::atoi(it->second.c_str());
  }
  double getDouble(const std::string& name, double def = 0.0) const {
    auto it = values_.find(name);
    return it == values_.end() ? def : std::atof(it->second.c_str());
  }
  bool getFlag(const std::string& name) const { return has(name) && get(name) != "0"; }
  const std::vector<std::string>& positionals() const { return positionalValues_; }
  std::string positional(size_t i, const std::string& def = "") const {
    return i < positionalValues_.size() ? positionalValues_[i] : def;
  }

  void usage() const {
    fprintf(stderr, "%s - %s\n\nUsage: %s [options]", program_.c_str(), description_.c_str(), program_.c_str());
    for (const auto& p : positionals_) fprintf(stderr, p.required ? " <%s>" : " [%s]", p.name.c_str());
    fprintf(stderr, "\n\n");
    for (const auto& p : positionals_) fprintf(stderr, "  %-28s %s\n", p.name.c_str(), p.help.c_str());
    fprintf(stderr, "\nOptions:\n");
    for (const auto& s : specs_) {
      std::string left;
      if (s.shortName) left += std::string("-") + s.shortName + ", ";
      else left += "    ";
      left += "--" + s.longName;
      if (!s.valueName.empty()) left += " <" + s.valueName + ">";
      std::string help = s.help;
      if (!s.defaultValue.empty()) help += " (default: " + s.defaultValue + ")";
      fprintf(stderr, "  %-28s %s\n", left.c_str(), help.c_str());
    }
    fprintf(stderr, "  %-28s %s\n", "-h, --help", "show this help");
  }

 private:
  struct Positional {
    std::string name, help;
    bool required;
  };
  const OptionSpec* findLong(const std::string& n) const {
    for (const auto& s : specs_)
      if (s.longName == n) return &s;
    return nullptr;
  }
  const OptionSpec* findShort(char c) const {
    for (const auto& s : specs_)
      if (s.shortName == c) return &s;
    return nullptr;
  }
  bool error(const std::string& msg) const {
    fprintf(stderr, "%s: %s\n\n", program_.c_str(), msg.c_str());
    usage();
    return false;
  }
  std::string program_, description_;
  std::vector<OptionSpec> specs_;
  std::vector<Positional> positionals_;
  std::map<std::string, std::string> values_;
  std::vector<std::string> positionalValues_;
};

// Simple console progress bar (stderr). Call update(0..1); finish() prints newline.
class ProgressBar {
 public:
  explicit ProgressBar(bool enabled = true) : enabled_(enabled) {}
  void update(double fraction, const std::string& suffix = "") {
    if (!enabled_) return;
    int pct = int(fraction * 100.0 + 0.5);
    if (pct == lastPct_ && suffix == lastSuffix_) return;
    lastPct_ = pct;
    lastSuffix_ = suffix;
    int width = 40;
    int filled = int(fraction * width + 0.5);
    std::string bar(size_t(filled), '#');
    bar.append(size_t(width - filled), '.');
    fprintf(stderr, "\r[%s] %3d%% %s", bar.c_str(), pct, suffix.c_str());
    fflush(stderr);
  }
  void finish() {
    if (enabled_) fprintf(stderr, "\n");
  }

 private:
  bool enabled_;
  int lastPct_ = -1;
  std::string lastSuffix_;
};

}  // namespace cli
}  // namespace mats
