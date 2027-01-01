// SPDX-License-Identifier: GPL-2.0-or-later
// Link-time ioctl stand-in. Real file-backed MMAP, synthetic V4L2 completions.
#include "core.hpp"
#include <cstdarg>
#include <deque>
#include <sys/stat.h>
static std::deque<unsigned> queued;
static int remaining = 0;
static constexpr unsigned length = 2 * 1024 * 1024;
extern "C" int __wrap_ioctl(int, unsigned long op, ...) {
  va_list args;
  va_start(args, op);
  void *p = va_arg(args, void *);
  va_end(args);
  auto b = static_cast<v4l2_buffer *>(p);
  switch (op) {
  case VIDIOC_S_FMT:
  case VIDIOC_S_PARM:
  case VIDIOC_REQBUFS:
  case VIDIOC_STREAMON:
  case VIDIOC_STREAMOFF:
    return 0;
  case VIDIOC_QUERYBUF:
    b->length = length;
    b->m.offset = length * b->index;
    return 0;
  case VIDIOC_QBUF:
    queued.push_back(b->index);
    return 0;
  case VIDIOC_DQBUF:
    if (!remaining || queued.empty()) {
      errno = EAGAIN;
      return -1;
    }
    b->index = queued.front();
    queued.pop_front();
    b->bytesused = length;
    b->timestamp.tv_sec = 1;
    if (remaining == 2)
      b->flags = V4L2_BUF_FLAG_ERROR;
    --remaining;
    return 0;
  default:
    errno = EINVAL;
    return -1;
  }
}
int main() {
  char path[] = "/tmp/lumenox-test-XXXXXX";
  int fd = mkstemp(path);
  check(fd >= 0, "tempfile");
  unlink(path);
  check(ftruncate(fd, length * 4) == 0, "file size");
  Camera camera;
  Mode m = profile("720p60");
  camera.start("/proc/self/fd/" + std::to_string(fd), m);
  close(fd);
  auto jpeg = bars(m);
  check(jpeg.size() < length, "frame too large");
  memcpy(camera.maps[2].p, jpeg.data(), jpeg.size());
  remaining = 3;
  v4l2_buffer b{};
  check(camera.newest(b) && b.index == 2, "drain to newest");
  check(stats.bad == 1 && stats.skipped == 1 && stats.stamp == 2,
        "error, skipped and timestamp counters");
  Frame frame;
  Decoder decoder;
  check(decoder.run(static_cast<unsigned char *>(camera.maps[b.index].p),
                    jpeg.size(), m, frame),
        "decode mapped frame");
  camera.call(VIDIOC_QBUF, &b);
  check(queued.size() == 4 && !camera.newest(b), "all buffers returned");
}
