// SPDX-License-Identifier: GPL-2.0-or-later
#include "picture.hpp"
#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Value_Slider.H>
#include <FL/fl_ask.H>
#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <linux/videodev2.h>
#include <sstream>
#include <stdexcept>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>
namespace fs = std::filesystem;
using std::string;
const char *profiles[] = {"1080p50", "1080p30", "720p60"};
const char *flags[] = {"--window", "--vsync", "--bicubic",
                       "--mute",   "--709",   "--limited"};
constexpr int buffers[] = {20, 40, 60, 100};
struct Settings {
  int volume = 100, buffer = 1;
  bool meters = false;
  string device, input = "auto", output = "default";
  int profile = 0, aspect = 0, sharp = 0;
  bool options[6]{};
  std::vector<string> arguments() const {
    std::vector<string> args{"--device",   device,
                             "--profile",  profiles[profile],
                             "--input",    input,
                             "--output",   output,
                             "--aspect",   aspects[aspect],
                             "--sharpen",  std::to_string(sharp),
                             "--audio-ms", std::to_string(buffers[buffer]),
                             "--volume",   std::to_string(volume)};
    if (meters)
      args.emplace_back("--meters");
    for (int i = 0; i < 6; i++)
      if (options[i])
        args.emplace_back(flags[i]);
    return args;
  }
  void read(std::istream &in) {
    string line;
    while (std::getline(in, line)) {
      auto pos = line.find('=');
      if (pos == string::npos)
        continue;
      string key = line.substr(0, pos), v = line.substr(pos + 1);
      if (key == "device")
        device = v;
      if (key == "volume" && !v.empty() && v.size() <= 3 &&
          v.find_first_not_of("0123456789") == string::npos &&
          std::stoi(v) <= 100)
        volume = std::stoi(v);
      if (key == "audio-ms")
        for (int i = 0; i < 4; i++)
          if (v == std::to_string(buffers[i]))
            buffer = i;
      if (key == "meters")
        meters = v == "1";
      if (key == "input" && !v.empty())
        input = v;
      if (key == "output" && !v.empty())
        output = v;
      try {
        if (key == "aspect")
          aspect = aspectIndex(v);
        if (key == "sharpen")
          sharp = sharpIndex(v);
      } catch (
          const std::invalid_argument &) { /* Ignore malformed saved values. */
      }
      if (key == "profile")
        for (int i = 0; i < 3; i++)
          if (v == profiles[i])
            profile = i;
      for (int i = 0; i < 6; i++)
        if (key == flags[i] + 2)
          options[i] = v == "1";
    }
  }
  string encode() const {
    std::ostringstream s;
    s << "volume=" << volume << "\naudio-ms=" << buffers[buffer]
      << "\nmeters=" << meters << "\n";
    s << "aspect=" << aspects[aspect] << "\nsharpen=" << sharp
      << "\ndevice=" << device << "\nprofile=" << profiles[profile]
      << "\ninput=" << input << "\noutput=" << output << "\n";
    for (int i = 0; i < 6; i++)
      s << flags[i] + 2 << "=" << options[i] << "\n";
    return s.str();
  }
};
fs::path config() {
  auto root = getenv("XDG_CONFIG_HOME"), home = getenv("HOME");
  if (root && *root == '/')
    return fs::path(root) / "lumenox/settings";
  if (home && *home == '/')
    return fs::path(home) / ".config/lumenox/settings";
  throw std::runtime_error("Set HOME or XDG_CONFIG_HOME");
}
void save(const fs::path &path, const Settings &s) {
  fs::create_directories(path.parent_path());
  string temp = path.string() + ".XXXXXX", data = s.encode();
  int fd = mkstemp(temp.data());
  if (fd < 0)
    throw std::runtime_error(strerror(errno));
  bool ok = write(fd, data.data(), data.size()) == ssize_t(data.size());
  if (close(fd) || !ok || rename(temp.c_str(), path.c_str())) {
    unlink(temp.c_str());
    throw std::runtime_error("Could not save launcher settings");
  }
}
struct Device {
  string path, name;
};
bool usable(const v4l2_capability &cap) {
  auto c = cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps
                                                   : cap.capabilities;
  return (c & V4L2_CAP_VIDEO_CAPTURE) && (c & V4L2_CAP_STREAMING);
}
string stable(const fs::path &p) {
  std::error_code ec;
  for (auto &entry : fs::directory_iterator("/dev/v4l/by-id", ec))
    if (fs::equivalent(p, entry.path(), ec))
      return entry.path().string();
  return p.string();
}
std::vector<Device> scan() {
  std::vector<Device> out;
  for (auto &e : fs::directory_iterator("/dev")) {
    auto n = e.path().filename().string();
    if (n.compare(0, 5, "video") || n.size() == 5 ||
        n.find_first_not_of("0123456789", 5) != string::npos)
      continue;
    int fd = open(e.path().c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
      continue;
    v4l2_capability cap{};
    v4l2_fmtdesc fmt{};
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    bool found = false;
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0 && usable(cap)) {
      for (; ioctl(fd, VIDIOC_ENUM_FMT, &fmt) == 0; fmt.index++) {
        if (fmt.pixelformat == V4L2_PIX_FMT_MJPEG) {
          found = true;
          break;
        }
      }
    }
    close(fd);
    if (found) {
      string name(reinterpret_cast<char *>(cap.card),
                  strnlen(reinterpret_cast<char *>(cap.card), sizeof cap.card));
      for (char &c : name)
        if (strchr("/&|@_\\", c))
          c = ' ';
      out.push_back({stable(e.path()), name + "  (" + n + ")"});
    }
  }
  std::sort(out.begin(), out.end(), [](auto &a, auto &b) {
    auto rank = [](const Device &d) {
      return d.name.find("USB3.0 Capture") == string::npos;
    };
    return rank(a) != rank(b) ? rank(a) < rank(b) : a.path < b.path;
  });
  return out;
}
int test() {
  Settings a;
  a.device = "/dev/video7";
  a.input = "plughw:CARD=X,DEV=0";
  a.volume = 35;
  a.buffer = 3;
  a.meters = true;
  a.profile = 2;
  a.aspect = 2;
  a.sharp = 3;
  a.options[1] = true;
  std::istringstream data(a.encode() + "profile=bogus\nunknown=value\n");
  Settings b;
  b.read(data);
  v4l2_capability c{};
  c.capabilities = V4L2_CAP_DEVICE_CAPS | V4L2_CAP_VIDEO_CAPTURE;
  c.device_caps = V4L2_CAP_META_CAPTURE | V4L2_CAP_STREAMING;
  if (usable(c))
    return 1;
  c.device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
  return !usable(c) || a.arguments() != b.arguments() ||
         b.arguments().back() != "--vsync";
}
struct Launcher {
  Fl_Double_Window win{480, 532, "Lumenox"};
  Fl_Box title{24, 14, 430, 36, "Lumenox"};
  Fl_Choice devices{24, 82, 332, 30, "Capture device"};
  Fl_Button refresh{364, 82, 92, 30, "Refresh"};
  Fl_Choice mode{24, 148, 432, 30, "Video profile"};
  Fl_Check_Button checks[6] = {
      {24, 188, 140, 26, "Windowed"}, {170, 188, 140, 26, "VSync"},
      {316, 188, 140, 26, "Bicubic"}, {24, 216, 140, 26, "Mute"},
      {170, 216, 140, 26, "BT.709"},  {316, 216, 140, 26, "Limited range"}};
  Fl_Choice aspect{24, 270, 208, 30, "Picture size"},
      sharp{248, 270, 208, 30, "Sharpening"};
  Fl_Input input{24, 338, 260, 28, "ALSA input"};
  Fl_Input output{296, 338, 160, 28, "ALSA output"};
  Fl_Value_Slider gain{24, 398, 190, 28, "Volume (%)"};
  Fl_Choice buffer{228, 398, 110, 28, "Buffer"};
  Fl_Check_Button meters{348, 398, 108, 28, "Meters"};
  Fl_Box status{24, 436, 432, 30};
  Fl_Return_Button start{272, 476, 184, 36, "Start preview"};
  std::vector<Device> list;
  Settings prefs;
  void reload() {
    string wanted = prefs.device;
    if (devices.value() >= 0 && size_t(devices.value()) < list.size())
      wanted = list[devices.value()].path;
    devices.clear();
    list = scan();
    int pick = 0;
    for (size_t i = 0; i < list.size(); ++i) {
      devices.add(list[i].name.c_str());
      if (list[i].path == wanted)
        pick = int(i);
    }
    if (list.empty()) {
      start.deactivate();
      devices.deactivate();
      status.label("Connect an accessible MJPEG device and click Refresh.");
    } else {
      devices.activate();
      devices.value(pick);
      start.activate();
      status.label(!wanted.empty() && list[pick].path != wanted
                       ? "Saved device unavailable. Check selection."
                       : "Settings are saved when you start preview.");
    }
  }
  void launch() {
    if (devices.value() < 0 || size_t(devices.value()) >= list.size())
      return;
    prefs.device = list[devices.value()].path;
    prefs.profile = mode.value();
    prefs.aspect = aspect.value();
    prefs.sharp = sharp.value();
    prefs.volume = int(gain.value());
    prefs.buffer = buffer.value();
    prefs.meters = meters.value();
    prefs.input = input.value();
    prefs.output = output.value();
    if (prefs.input.empty() || prefs.output.empty()) {
      fl_alert("Enter both ALSA device names.");
      return;
    }
    for (int i = 0; i < 6; i++)
      prefs.options[i] = checks[i].value();
    try {
      save(config(), prefs);
    } catch (const std::exception &e) {
      fl_alert("%s", e.what());
      return;
    }
    auto args = prefs.arguments();
    args.insert(args.begin(),
                (fs::read_symlink("/proc/self/exe").parent_path() / "lumenox")
                    .string());
    std::vector<char *> argv;
    for (auto &arg : args)
      argv.push_back(arg.data());
    argv.push_back(nullptr);
    execv(argv[0], argv.data());
    fl_alert("Cannot run Lumenox: %s", strerror(errno));
  }
  Launcher() {
    win.end();
    title.align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT);
    title.labelfont(FL_BOLD);
    title.labelsize(24);
    for (Fl_Widget *w : std::vector<Fl_Widget *>{&devices, &mode, &aspect,
                                                 &sharp, &input, &output})
      w->align(FL_ALIGN_TOP_LEFT);
    status.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    status.labelsize(13);
    std::ifstream in(config());
    prefs.read(in);
    mode.add("1920 x 1080   50 fps|1920 x 1080   30 fps|1280 x 720   60 fps");
    mode.value(prefs.profile);
    aspect.add("Fit original|Stretch to screen|Crop to fill");
    aspect.value(prefs.aspect);
    sharp.add("Off|1 - Light|2 - Medium|3 - Strong|4 - Maximum");
    sharp.value(prefs.sharp);
    for (int i = 0; i < 6; i++)
      checks[i].value(prefs.options[i]);
    gain.type(FL_HOR_NICE_SLIDER);
    gain.bounds(0, 100);
    gain.step(1);
    gain.value(prefs.volume);
    gain.align(FL_ALIGN_TOP_LEFT);
    buffer.align(FL_ALIGN_TOP_LEFT);
    buffer.add("20 ms|40 ms|60 ms|100 ms");
    buffer.value(prefs.buffer);
    meters.value(prefs.meters);
    input.tooltip("auto matches USB audio to the selected video device");
    input.value(prefs.input.c_str());
    output.value(prefs.output.c_str());
    refresh.callback(
        [](Fl_Widget *, void *p) { static_cast<Launcher *>(p)->reload(); },
        this);
    start.callback(
        [](Fl_Widget *, void *p) { static_cast<Launcher *>(p)->launch(); },
        this);
    reload();
  }
};
int main(int argc, char **argv) try {
  if (argc == 2 && string(argv[1]) == "--test")
    return test();
  Fl::scheme("gtk+");
  Launcher ui;
  ui.win.show();
  if (argc == 2 && string(argv[1]) == "--smoke")
    Fl::add_timeout(
        .3, [](void *p) { static_cast<Fl_Window *>(p)->hide(); }, &ui.win);
  return Fl::run();
} catch (const std::exception &e) {
  fprintf(stderr, "%s\n", e.what());
  return 1;
}
