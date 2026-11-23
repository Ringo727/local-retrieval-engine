#pragma once

#include <map>
#include <stdexcept>
#include <string>

namespace lre {

// Minimal command-line parser for "--name value" options. "--name" with no
// following value (end of arguments, or followed by another "--option") is
// treated as a boolean flag.
class Args {
public:
    Args(int argc, char** argv) {
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg.rfind("--", 0) != 0) throw std::runtime_error("unexpected argument: " + arg);
            const std::string name = arg.substr(2);
            if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
                options_[name] = argv[++i];
            } else {
                options_[name] = "";
            }
        }
    }

    bool has(const std::string& name) const { return options_.count(name) > 0; }

    std::string get(const std::string& name, const std::string& fallback = "") const {
        auto it = options_.find(name);
        return it == options_.end() ? fallback : it->second;
    }

    std::string require(const std::string& name) const {
        auto it = options_.find(name);
        if (it == options_.end() || it->second.empty()) {
            throw std::runtime_error("missing required option --" + name);
        }
        return it->second;
    }

    double get_double(const std::string& name, double fallback) const {
        return has(name) ? std::stod(require(name)) : fallback;
    }

    long long get_int(const std::string& name, long long fallback) const {
        return has(name) ? std::stoll(require(name)) : fallback;
    }

private:
    std::map<std::string, std::string> options_;
};

}  // namespace lre
