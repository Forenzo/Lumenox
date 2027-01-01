// SPDX-License-Identifier: GPL-2.0-or-later
#include "core.hpp"
#include "display.hpp"
#include <csignal>
#include <ctime>
volatile std::sig_atomic_t interrupted = 0;
void interrupt(int) { interrupted = 1; }
void test() {
  auto fit = pictureRect(1680, 1050, 1920, 1080, 0),
       fill = pictureRect(1680, 1050, 1920, 1080, 1),
       crop = pictureRect(1680, 1050, 1920, 1080, 2);
  check(fit.width == 1680 && fit.height == 945 && fill.width == 1680 &&
            fill.height == 1050 && crop.width == 1867 && crop.height == 1050,
        "iMac geometry");
  check(pictureRect(2560, 1080, 1280, 720, 2).height == 1440, "wide crop");
  Mode m = profile("720p60");
  Decoder d;
  Frame f, g;
  auto j = bars(m);
  check(d.run(j.data(), j.size(), m, f), "JPEG decode");
  auto reference = f.yuv;
  check(reference.size() == size_t(2 * m.w * m.h), "422 size");
  check(!d.run(j.data(), j.size(), profile("1080p50"), f), "size mismatch");
  check(!d.run(j.data(), 3, m, f), "tiny input");
  check(d.run(j.data(), j.size() - 2, m, f) && f.yuv == reference &&
            stats.repaired == 1,
        "missing EOI");
  latest.publish(f);
  g.yuv = {42};
  latest.publish(g);
  check(latest.take(f) && f.yuv == Bytes{42} && stats.skipped == 1 &&
            !latest.take(g),
        "latest frame");
  puts("JPEG and mailbox tests passed");
}
struct Workers {
  std::thread video, audio;
  ~Workers() {
    stats.stop = true;
    if (video.joinable())
      video.join();
    if (audio.joinable())
      audio.join();
  }
};
int main(int argc, char **argv) try {
  string source = "/dev/video0", preset = "1080p50",
         input = "plughw:CARD=Capture,DEV=0", output = "default";
  Display display;
  bool demo = false, verify = false, audio = true;
  int secondsLimit = 0, latency = 40, vsync = 0;
  for (int i = 1; i < argc; i++) {
    string arg = argv[i];
    auto value = [&]() {
      check(++i < argc, "Missing value for " + arg);
      return string(argv[i]);
    };
    if (arg == "--help") {
      puts(R"(Lumenox 0.1.2
 --profile 1080p50|1080p30|720p60  --device /dev/video0
 --aspect fit|stretch|crop --sharpen 0..4 (A cycles aspect, S cycles sharpening)
 --window --vsync --limited --709 --bicubic
 --mute --input plughw:CARD=Capture,DEV=0 --output default --audio-ms 40
 --seconds N --demo --test --check-gl
 F fullscreen | B filtering | R range | C matrix | Q or Esc quit)");
      return 0;
    } else if (arg == "--test") {
      test();
      return 0;
    } else if (arg == "--demo")
      demo = true;
    else if (arg == "--check-gl") {
      verify = demo = true;
      display.full = false;
    } else if (arg == "--device")
      source = value();
    else if (arg == "--profile")
      preset = value();
    else if (arg == "--window")
      display.full = false;
    else if (arg == "--vsync")
      vsync = 1;
    else if (arg == "--limited")
      display.limited = true;
    else if (arg == "--709")
      display.hd = true;
    else if (arg == "--aspect")
      display.aspect = aspectIndex(value());
    else if (arg == "--sharpen")
      display.sharp = sharpIndex(value());
    else if (arg == "--bicubic")
      display.cubic = true;
    else if (arg == "--mute")
      audio = false;
    else if (arg == "--input")
      input = value();
    else if (arg == "--output")
      output = value();
    else if (arg == "--audio-ms")
      latency = std::stoi(value());
    else if (arg == "--seconds") {
      secondsLimit = std::stoi(value());
      check(secondsLimit > 0, "Need positive duration");
    } else
      throw std::runtime_error("Unknown flag " + arg);
  }
  check(latency >= 10 && latency <= 500, "Audio buffer must be 10..500 ms");
  check(!verify || (!display.hd && !display.limited),
        "GL check needs full range 601");
  Mode m = profile(preset);
  display.init(m, vsync);
  if (verify)
    SDL_SetWindowSize(display.w, 960, 600); // Exercise 16:10 presentation.
  std::signal(SIGINT, interrupt);
  std::signal(SIGTERM, interrupt);
  Workers workers;
  workers.video = std::thread(produce, m, source, demo);
  if (audio && !demo)
    workers.audio = std::thread(monitorAudio, input, output, latency);
  Frame f;
  auto start = Clock::now(), last = start;
  auto cpu = std::clock();
  unsigned long count = 0, total = 0, rec = 0, dec = 0, us = 0;
  double age = 0;
  while (!stats.stop && !interrupted) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_QUIT)
        stats.stop = true;
      if (e.type != SDL_KEYDOWN || e.key.repeat)
        continue;
      switch (e.key.keysym.sym) {
      case SDLK_q:
      case SDLK_ESCAPE:
        stats.stop = true;
        break;
      case SDLK_f:
        if (!SDL_SetWindowFullscreen(
                display.w, display.full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP)) {
          display.full = !display.full;
          SDL_ShowCursor(!display.full);
        }
        break;
      case SDLK_a:
        display.aspect = (display.aspect + 1) % 3;
        break;
      case SDLK_s:
        display.sharp = (display.sharp + 1) % 5;
        break;
      case SDLK_b:
        display.cubic = !display.cubic;
        break;
      case SDLK_r:
        display.limited = !display.limited;
        break;
      case SDLK_c:
        display.hd = !display.hd;
        break;
      }
    }
    if (latest.take(f)) {
      display.draw(f, verify);
      ++count;
      ++total;
      age += duration<double, std::milli>(Clock::now() - f.arrival).count();
      if (verify) {
        puts("GL colour bars passed");
        break;
      }
    }
    auto now = Clock::now();
    double dt = duration<double>(now - last).count();
    bool finished = secondsLimit && now - start >= seconds(secondsLimit);
    if (dt >= 1 || finished) {
      auto r = stats.received.load(), d = stats.decoded.load(),
           u = stats.micros.load();
      auto c = std::clock();
      char line[512];
      snprintf(line, sizeof line,
               "Lumenox %s %s %s %s %s sharp=%d | in %.1f show %.1f fps decode "
               "%.2f ms "
               "swap-age %.2f ms CPU %.1f%% | skipped %lu bad %lu EOI %lu ts "
               "%lu audio-err %lu",
               preset.c_str(), display.limited ? "TV" : "full",
               display.hd ? "709" : "601", display.cubic ? "catmull" : "linear",
               aspects[display.aspect], display.sharp, (r - rec) / dt,
               count / dt, d > dec ? (u - us) * .001 / (d - dec) : 0,
               count ? age / count : 0, 100. * (c - cpu) / CLOCKS_PER_SEC / dt,
               stats.skipped.load(), stats.bad.load(), stats.repaired.load(),
               stats.stamp.load(), stats.xruns.load());
      fprintf(stderr, "%s\n", line);
      SDL_SetWindowTitle(display.w, line);
      last = now;
      cpu = c;
      rec = r;
      dec = d;
      us = u;
      count = 0;
      age = 0;
    }
    if (finished)
      break;
    if (!total && now - start > seconds(6))
      throw std::runtime_error("No usable frames in six seconds. Check HDMI, "
                               "device and MJPG 422 format.");
  }
  fprintf(stderr, "%lu swaps total\n", total);
  return stats.failed || ((secondsLimit || verify) && !total) ? 1 : 0;
} catch (const std::exception &e) {
  fprintf(stderr, "Lumenox: %s\n", e.what());
  return 1;
}
