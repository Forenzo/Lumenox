// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "core.hpp"
#include <filesystem>
#include <fstream>
namespace audio {
namespace fs = std::filesystem;
constexpr int block = 240;
struct Levels {
  std::atomic<int> peak[2]{};
  std::atomic<unsigned long> frames{0}, written{0};
  std::atomic<int> volume{100};
  std::atomic<const char *> state{"off"};
  void process(short *data, int n) {
    int gain = volume.load(), maxima[2] = {};
    for (int i = 0; i < 2 * n; i++) {
      int v = data[i];
      maxima[i % 2] = std::max(maxima[i % 2], std::abs(v));
      data[i] = short(v * gain / 100);
    }
    for (int i = 0; i < 2; i++)
      if (maxima[i] > peak[i].load())
        peak[i] = maxima[i];
    frames += n;
  }
} levels;

// Walk through the interface to the physical USB device. Never substitute
// a built-in microphone when the selected capture device has no audio.
fs::path usbParent(fs::path p) {
  std::error_code ec;
  p = fs::canonical(p, ec);
  while (!ec && !p.empty() && p != p.root_path()) {
    if (fs::exists(p / "idVendor", ec) && fs::exists(p / "idProduct", ec))
      return p;
    p = p.parent_path();
  }
  return {};
}
string match(const string &source, fs::path sys = "/sys/class") {
  std::error_code ec;
  auto node = fs::canonical(source, ec).filename();
  if (ec)
    return {};
  auto usb = usbParent(sys / "video4linux" / node / "device");
  if (usb.empty())
    return {};
  for (auto &entry : fs::directory_iterator(sys / "sound", ec)) {
    string n = entry.path().filename();
    int card, dev, k = 0;
    if (sscanf(n.c_str(), "pcmC%dD%dc%n", &card, &dev, &k) != 2 ||
        k != int(n.size()))
      continue;
    auto dir = sys / "sound" / ("card" + std::to_string(card));
    if (usbParent(dir / "device") != usb)
      continue;
    string id;
    if (std::ifstream(dir / "id") >> id)
      return "plughw:CARD=" + id + ",DEV=" + std::to_string(dev);
  }
  return {};
}
struct Pcm {
  snd_pcm_t *h = nullptr;
  bool capture = false;
  ~Pcm() {
    if (h)
      snd_pcm_close(h);
  }
  bool ok(int rc, const char *step) {
    if (rc >= 0)
      return true;
    fprintf(stderr, "Audio %s %s: %s\n", capture ? "input" : "output", step,
            snd_strerror(rc));
    return false;
  }
  bool open(const string &name, bool input, int latency) {
    capture = input;
    return ok(snd_pcm_open(&h, name.c_str(),
                           input ? SND_PCM_STREAM_CAPTURE
                                 : SND_PCM_STREAM_PLAYBACK,
                           SND_PCM_NONBLOCK),
              name.c_str()) &&
           ok(snd_pcm_set_params(h, SND_PCM_FORMAT_S16_LE,
                                 SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 1,
                                 latency * 1000),
              "configure");
  }
  bool begin() {
    if (!capture || snd_pcm_state(h) == SND_PCM_STATE_RUNNING)
      return true;
    snd_pcm_sw_params_t *sw;
    snd_pcm_sw_params_alloca(&sw);
    return ok(snd_pcm_sw_params_current(h, sw), "parameters") &&
           ok(snd_pcm_sw_params_set_start_threshold(h, sw, 1),
              "start threshold") &&
           ok(snd_pcm_sw_params_set_avail_min(h, sw, block),
              "minimum available") &&
           ok(snd_pcm_sw_params(h, sw), "apply parameters") &&
           ok(snd_pcm_start(h), "start");
  }
  bool retry(int r) {
    if (r == 0 || r == -EAGAIN) {
      r = snd_pcm_wait(h, 10);
      if (r >= 0)
        return true;
    }
    ++stats.xruns;
    if (r == -ESTRPIPE)
      return false; // reopen without blocking shutdown in resume
    return ok(snd_pcm_recover(h, r, 1), "recover") && begin();
  }
};
void session(const string &name, const string &output, int latency) {
  Pcm in, out;
  if (!in.open(name, true, latency) || !out.open(output, false, latency) ||
      !in.begin())
    return;
  fprintf(stderr, "Audio %s -> %s, capture %s\n", name.c_str(), output.c_str(),
          snd_pcm_state_name(snd_pcm_state(in.h)));
  levels.state = "running";
  short data[block * 2]{};
  auto progress = Clock::now();
  while (!stats.stop) {
    if (Clock::now() - progress > seconds(2))
      return;
    auto n = snd_pcm_readi(in.h, data, block);
    if (n <= 0) {
      if (!in.retry(n))
        return;
      continue;
    }
    levels.process(data, n);
    for (long done = 0; done < n && !stats.stop;) {
      auto r = snd_pcm_writei(out.h, data + done * 2, n - done);
      if (r <= 0) {
        if (Clock::now() - progress > seconds(2) || !out.retry(r))
          return;
        continue;
      }
      done += r;
      levels.written += r;
      progress = Clock::now();
    }
  }
}
void monitor(string source, string input, string output, int latency) {
  levels.state = "waiting-video";
  while (!stats.stop && !stats.decoded)
    std::this_thread::sleep_for(milliseconds(10));
  while (!stats.stop) {
    levels.state = "opening";
    try {
      string name = input == "auto" ? match(source) : input;
      if (name.empty())
        fprintf(stderr,
                "Audio: no matching USB capture PCM for %s. Set --input "
                "explicitly.\n",
                source.c_str());
      else
        session(name, output, latency);
    } catch (const std::exception &e) {
      fprintf(stderr, "Audio: %s\n", e.what());
    }
    levels.state = "retry";
    for (int i = 0; i < 40 && !stats.stop; i++)
      std::this_thread::sleep_for(milliseconds(50));
  }
}
} // namespace audio
