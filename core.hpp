// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <alsa/asoundlib.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <mutex>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <thread>
#include <turbojpeg.h>
#include <unistd.h>
#include <vector>
using namespace std::chrono;
using Clock = steady_clock;
using Bytes = std::vector<unsigned char>;
using std::string;
inline void check(bool ok, string message) {
  if (!ok)
    throw std::runtime_error(message);
}
struct Mode {
  int w, h, fps;
};
Mode profile(string name) {
  if (name == "1080p50")
    return {1920, 1080, 50};
  if (name == "1080p30")
    return {1920, 1080, 30};
  if (name == "720p60")
    return {1280, 720, 60};
  throw std::runtime_error("Unknown profile: " + name);
}
struct Stats {
  std::atomic<bool> stop{false}, failed{false};
  std::atomic<unsigned long> received{}, skipped{}, bad{}, repaired{}, stamp{},
      decoded{}, micros{}, xruns{};
} stats;
struct Frame {
  Bytes yuv;
  Clock::time_point arrival;
};
// Producer and consumer each own a private frame. Only exchange ownership under
// lock.
struct Latest {
  Frame pending;
  bool ready = false;
  std::mutex lock;
  std::condition_variable cv;
  void publish(Frame &f) {
    {
      std::lock_guard<std::mutex> g(lock);
      if (ready)
        ++stats.skipped;
      std::swap(pending, f);
      ready = true;
    }
    cv.notify_one();
  }
  bool take(Frame &f) {
    std::unique_lock<std::mutex> g(lock);
    if (!cv.wait_for(g, milliseconds(10), [&] { return ready; }))
      return false;
    std::swap(f, pending);
    ready = false;
    return true;
  }
} latest;
struct Decoder {
  tjhandle d = tjInitDecompress();
  Bytes patch;
  Decoder() { check(d, "TurboJPEG init failed"); }
  ~Decoder() { tjDestroy(d); }
  bool run(const unsigned char *p, size_t n, Mode m, Frame &f) {
    if (n < 4 || p[0] != 255 || p[1] != 216)
      return false;
    if (p[n - 2] != 255 || p[n - 1] != 217) {
      patch.assign(p, p + n);
      patch.push_back(255);
      patch.push_back(217);
      p = patch.data();
      n += 2;
      ++stats.repaired;
    }
    int w, h, s, c;
    if (tjDecompressHeader3(d, p, n, &w, &h, &s, &c) || w != m.w || h != m.h ||
        s != TJSAMP_422 || c != TJCS_YCbCr)
      return false;
    f.yuv.resize(2 * w * h);
    return tjDecompressToYUV2(d, p, n, f.yuv.data(), w, 1, h,
                              TJFLAG_STOPONWARNING) == 0;
  }
};
// Synthetic full-range bars for tests and desktop smoke runs.
Bytes bars(Mode m) {
  Bytes rgb(m.w * m.h * 3);
  for (int i = 0; i < m.w * m.h; ++i) {
    int k = (i % m.w) * 8 / m.w;
    for (int j = 0; j < 3; ++j)
      rgb[3 * i + j] = (k & (4 >> j)) ? 255 : 0;
  }
  auto enc = tjInitCompress();
  check(enc, "compressor init");
  unsigned char *p = nullptr;
  unsigned long len = 0;
  int r = tjCompress2(enc, rgb.data(), m.w, 0, m.h, TJPF_RGB, &p, &len,
                      TJSAMP_422, 95, 0);
  tjDestroy(enc);
  check(!r, "bar compression");
  Bytes out(p, p + len);
  tjFree(p);
  return out;
}
struct Camera {
  int fd = -1;
  bool streaming = false;
  v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  struct Mapping {
    void *p;
    size_t n;
  };
  std::vector<Mapping> maps;
  long long last = 0;
  ~Camera() {
    if (streaming)
      ioctl(fd, VIDIOC_STREAMOFF, &type);
    for (auto b : maps)
      munmap(b.p, b.n);
    if (fd >= 0)
      close(fd);
  }
  bool call(unsigned long cmd, void *p) {
    int r;
    do {
      r = ioctl(fd, cmd, p);
    } while (r < 0 && errno == EINTR);
    if (r >= 0)
      return true;
    if (cmd == VIDIOC_DQBUF && errno == EAGAIN)
      return false;
    throw std::runtime_error("V4L2 ioctl " + std::to_string(cmd) + ": " +
                             strerror(errno));
  }
  void start(string device, Mode m) {
    fd = open(device.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
      throw std::runtime_error(device + ": " + strerror(errno));
    v4l2_format f{};
    f.type = type;
    auto &fmt = f.fmt.pix;
    fmt.width = m.w;
    fmt.height = m.h;
    fmt.pixelformat = V4L2_PIX_FMT_MJPEG;
    fmt.field = V4L2_FIELD_ANY;
    call(VIDIOC_S_FMT, &f);
    check(int(fmt.width) == m.w && int(fmt.height) == m.h &&
              fmt.pixelformat == V4L2_PIX_FMT_MJPEG,
          "Requested MJPG mode unavailable");
    v4l2_streamparm sp{};
    sp.type = type;
    auto &t = sp.parm.capture.timeperframe;
    t = {1, unsigned(m.fps)};
    call(VIDIOC_S_PARM, &sp);
    fprintf(stderr, "Negotiated %dx%d MJPG %u/%u fps\n", m.w, m.h,
            t.denominator, t.numerator);
    v4l2_requestbuffers req{};
    req.type = type;
    req.memory = V4L2_MEMORY_MMAP;
    req.count = 4;
    call(VIDIOC_REQBUFS, &req);
    check(req.count >= 2, "Too few capture buffers");
    maps.reserve(req.count);
    for (unsigned i = 0; i < req.count; i++) {
      v4l2_buffer b{};
      b.type = type;
      b.memory = req.memory;
      b.index = i;
      call(VIDIOC_QUERYBUF, &b);
      void *p = mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                     b.m.offset);
      check(p != MAP_FAILED, "mmap failed");
      maps.push_back({p, b.length});
      call(VIDIOC_QBUF, &b);
    }
    call(VIDIOC_STREAMON, &type);
    streaming = true;
  }
  bool newest(v4l2_buffer &b) {
    pollfd poller{fd, POLLIN, 0};
    int r = poll(&poller, 1, 100);
    if (!r || (r < 0 && errno == EINTR))
      return false;
    check(r > 0 && (poller.revents & POLLIN),
          "Video disconnected or poll failed");
    bool held = false;
    for (size_t i = 0; i < maps.size(); ++i) {
      v4l2_buffer next{};
      next.type = type;
      next.memory = V4L2_MEMORY_MMAP;
      if (!call(VIDIOC_DQBUF, &next))
        break;
      ++stats.received;
      check(next.index < maps.size(), "Invalid buffer index");
      auto ts = next.timestamp.tv_sec * 1000000LL + next.timestamp.tv_usec;
      if (ts <= last)
        ++stats.stamp;
      last = ts;
      if (next.flags & V4L2_BUF_FLAG_ERROR || !next.bytesused ||
          next.bytesused > maps[next.index].n) {
        ++stats.bad;
        call(VIDIOC_QBUF, &next);
        continue;
      }
      if (held) {
        call(VIDIOC_QBUF, &b);
        ++stats.skipped;
      }
      b = next;
      held = true;
    }
    return held;
  }
};
void produce(Mode m, string path, bool demo) {
  try {
    Camera cam;
    Decoder decoder;
    Frame f;
    Bytes jpeg;
    if (demo)
      jpeg = bars(m);
    else
      cam.start(path, m);
    auto due = Clock::now();
    while (!stats.stop) {
      v4l2_buffer b{};
      if (demo) {
        std::this_thread::sleep_until(due);
        due += microseconds(1000000 / m.fps);
        ++stats.received;
      } else if (!cam.newest(b))
        continue;
      f.arrival = Clock::now();
      bool good =
          demo ? decoder.run(jpeg.data(), jpeg.size(), m, f)
               : decoder.run(static_cast<unsigned char *>(cam.maps[b.index].p),
                             b.bytesused, m, f);
      if (!demo)
        cam.call(VIDIOC_QBUF, &b);
      if (!good) {
        if (++stats.bad == 1)
          fprintf(stderr,
                  "Bad JPEG or unsupported subsampling (need YCbCr 422)\n");
        continue;
      }
      stats.micros +=
          duration_cast<microseconds>(Clock::now() - f.arrival).count();
      ++stats.decoded;
      latest.publish(f);
    }
  } catch (const std::exception &e) {
    fprintf(stderr, "%s\n", e.what());
    stats.failed = true;
    stats.stop = true;
  }
}
struct Pcm {
  snd_pcm_t *h = nullptr;
  ~Pcm() {
    if (h)
      snd_pcm_close(h);
  }
  bool start(const string &name, snd_pcm_stream_t stream, int latency) {
    int r = snd_pcm_open(&h, name.c_str(), stream, SND_PCM_NONBLOCK);
    if (r >= 0)
      r = snd_pcm_set_params(h, SND_PCM_FORMAT_S16_LE,
                             SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 1,
                             latency * 1000);
    if (r < 0)
      fprintf(stderr, "Audio %s: %s (video continues)\n", name.c_str(),
              snd_strerror(r));
    return r >= 0;
  }
  bool recover(int r) {
    ++stats.xruns;
    if (snd_pcm_recover(h, r, 1) >= 0)
      return true;
    fprintf(stderr, "Audio stopped: %s\n", snd_strerror(r));
    return false;
  }
};
void monitorAudio(string input, string output, int latency) {
  Pcm in, out;
  if (!in.start(input, SND_PCM_STREAM_CAPTURE, latency) ||
      !out.start(output, SND_PCM_STREAM_PLAYBACK, latency))
    return;
  short data[480];
  while (!stats.stop) {
    auto n = snd_pcm_readi(in.h, data, 240);
    if (n == -EAGAIN || !n) {
      snd_pcm_wait(in.h, 10);
      continue;
    }
    if (n < 0) {
      if (!in.recover(n))
        return;
      continue;
    }
    for (long done = 0; done < n && !stats.stop;) {
      auto r = snd_pcm_writei(out.h, data + done * 2, n - done);
      if (r == -EAGAIN || !r) {
        snd_pcm_wait(out.h, 10);
        continue;
      }
      if (r < 0) {
        if (!out.recover(r))
          return;
        break;
      }
      done += r;
    }
  }
}
