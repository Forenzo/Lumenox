// SPDX-License-Identifier: GPL-2.0-or-later
#include "audio.hpp"
int main() {
  using namespace audio;
  Pcm in;
  check(in.open("null", true, 100), "null PCM");
  snd_pcm_sw_params_t *sw;
  snd_pcm_sw_params_alloca(&sw);
  check(!snd_pcm_sw_params_current(in.h, sw) &&
            !snd_pcm_sw_params_set_start_threshold(in.h, sw, 4800) &&
            !snd_pcm_sw_params_set_avail_min(in.h, sw, 1200) &&
            !snd_pcm_sw_params(in.h, sw),
        "iMac parameters");
  check(snd_pcm_state(in.h) == SND_PCM_STATE_PREPARED, "prepared");
  check(in.begin() && snd_pcm_state(in.h) == SND_PCM_STATE_RUNNING,
        "explicit start");
  short buf[480]{};
  check(snd_pcm_readi(in.h, buf, 240) == 240, "read");
  check(!snd_pcm_drop(in.h) && !snd_pcm_prepare(in.h) && in.retry(-EPIPE) &&
            snd_pcm_state(in.h) == SND_PCM_STATE_RUNNING,
        "restart");
  short samples[] = {-32768, 2000, 12, -4000};
  levels.volume = 50;
  levels.process(samples, 2);
  check(samples[0] == -16384 && samples[3] == -2000 &&
            levels.peak[0] == 32768 && levels.peak[1] == 4000,
        "gain and peaks");
  char tmp[] = "/tmp/lumenox-audio-XXXXXX";
  check(mkdtemp(tmp), "temp directory");
  fs::path root(tmp);
  for (auto n : {"usb", "other"}) {
    fs::create_directories(root / n / "interface");
    std::ofstream(root / n / "idVendor") << "345f";
    std::ofstream(root / n / "idProduct") << "2130";
  }
  fs::create_directories(root / "video4linux/video5");
  fs::create_directory_symlink(root / "usb/interface",
                               root / "video4linux/video5/device");
  std::ofstream(root / "video5") << "";
  fs::create_directories(root / "sound/card3");
  fs::create_directories(root / "sound/pcmC3D0c");
  std::ofstream(root / "sound/card3/id") << "Capture";
  auto link = root / "sound/card3/device";
  fs::create_directory_symlink(root / "other/interface", link);
  check(match(root / "video5", root).empty(),
        "ignore identical unrelated USB device");
  fs::remove(link);
  fs::create_directory_symlink(root / "usb/interface", link);
  check(match(root / "video5", root) == "plughw:CARD=Capture,DEV=0",
        "USB match");
  fs::remove_all(root);
  stats.decoded = 1;
  std::thread worker(monitor, "", "null", "null", 100);
  for (int i = 0; i < 200 && levels.written < 240; i++)
    std::this_thread::sleep_for(milliseconds(5));
  stats.stop = true;
  worker.join();
  check(levels.written >= 240, "null loop throughput");
}
