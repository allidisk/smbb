#include "app/settings.hpp"

#include <fstream>
#include <sstream>
#include <string>

namespace smbg {
namespace {

struct Entry {
    const char* name;
    bool Settings::*field;
};
constexpr Entry kEntries[] = {
    {"fullscreen", &Settings::fullscreen},
    {"smooth", &Settings::smooth},
    {"run_ahead", &Settings::run_ahead},
    {"widescreen", &Settings::widescreen},
    {"separate_sound", &Settings::separate_sound},
    {"no_slowdown", &Settings::no_slowdown},
    {"infinite_lives", &Settings::infinite_lives},
    {"spin_jump", &Settings::spin_jump},
    {"wall_jump", &Settings::wall_jump},
    {"ground_pound", &Settings::ground_pound},
    {"step_down", &Settings::step_down},
    {"checkpoints", &Settings::checkpoints},
    {"carry_shells", &Settings::carry_shells},
    {"high_bounce", &Settings::high_bounce},
    {"flutter", &Settings::flutter},
};

}  // namespace

void Settings::load(const std::filesystem::path& file) {
    file_ = file;
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream w(line);
        std::string name, value;
        if (!(w >> name >> value) || name[0] == '#') continue;
        for (const Entry& e : kEntries)
            if (name == e.name) this->*e.field = value == "on";
    }
}

bool Settings::save() const {
    if (file_.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    std::ofstream o(file_, std::ios::trunc);
    o << "# Super Mario Beginnings settings (the Settings menu writes this file).\n";
    for (const Entry& e : kEntries) o << e.name << ' ' << (this->*e.field ? "on" : "off") << '\n';
    return bool(o);
}

}  // namespace smbg
