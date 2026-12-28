// SPDX-License-Identifier: GPL-2.0-only
#include "recorder.h"

#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#define FPV_POPEN _popen
#define FPV_PCLOSE _pclose
#else
#include <unistd.h>
#define FPV_POPEN popen
#define FPV_PCLOSE pclose
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace fpv {
namespace {

void write_be32(std::vector<uint8_t> &out, uint32_t v) {
  out.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
  out.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
  out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
  out.push_back(static_cast<uint8_t>(v & 0xff));
}

void append_png_chunk(std::vector<uint8_t> &out, const char type[4], const uint8_t *data, size_t len) {
  write_be32(out, static_cast<uint32_t>(len));
  const size_t type_pos = out.size();
  out.insert(out.end(), type, type + 4);
  if (len > 0) out.insert(out.end(), data, data + len);
  const uLong crc = crc32(crc32(0L, Z_NULL, 0), out.data() + type_pos, static_cast<uInt>(4 + len));
  write_be32(out, static_cast<uint32_t>(crc));
}

std::string shell_quote(const std::string &s) {
#ifdef _WIN32
  std::string out = "\"";
  for (char c : s) {
    if (c == '"') out += "\\\"";
    else out.push_back(c);
  }
  out.push_back('"');
  return out;
#else
  std::string out = "'";
  for (char c : s) {
    if (c == '\'') out += "'\\''";
    else out.push_back(c);
  }
  out.push_back('\'');
  return out;
#endif
}

bool file_executable(const std::string &p) {
  if (p.empty()) return false;
#ifdef _WIN32
  std::error_code ec;
  return std::filesystem::exists(p, ec);
#else
  return ::access(p.c_str(), X_OK) == 0;
#endif
}

std::filesystem::path executable_dir() {
#ifdef _WIN32
  wchar_t buf[32768];
  const DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
  if (n == 0 || n >= 32768) return {};
  return std::filesystem::path(buf).parent_path();
#elif defined(__APPLE__)
  char buf[4096];
  uint32_t n = sizeof(buf);
  if (_NSGetExecutablePath(buf, &n) != 0) return {};
  std::error_code ec;
  const auto resolved = std::filesystem::weakly_canonical(buf, ec);
  if (ec) return std::filesystem::path(buf).parent_path();
  return resolved.parent_path();
#else
  std::error_code ec;
  const auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
  if (ec) return {};
  return self.parent_path();
#endif
}

std::string find_bundled_ffmpeg() {
  const std::filesystem::path exe_dir = executable_dir();
  if (exe_dir.empty()) return {};
#ifdef _WIN32
  const char *bin = "ffmpeg.exe";
#else
  const char *bin = "ffmpeg";
#endif
  const std::filesystem::path cands[] = {
      exe_dir / bin,
      exe_dir / "ffmpeg" / bin,
      exe_dir / "ffmpeg" / "bin" / bin,
  };
  for (const auto &cand : cands) {
    if (file_executable(cand.string())) return cand.string();
  }
  return {};
}

}  // namespace

std::string default_capture_dir() {
  namespace fs = std::filesystem;
#ifdef _WIN32
  const char *home = std::getenv("USERPROFILE");
  fs::path base = home && home[0] ? fs::path(home) / "Videos" / "FPV-Display" : fs::path("recordings");
#elif defined(__APPLE__)
  const char *home = std::getenv("HOME");
  fs::path base = home && home[0] ? fs::path(home) / "Movies" / "FPV-QuadRX" : fs::path("recordings");
#else
  const char *home = std::getenv("HOME");
  fs::path base = home && home[0] ? fs::path(home) / "Videos" / "FPV-Display" : fs::path("recordings");
#endif
  std::error_code ec;
  fs::create_directories(base, ec);
  return base.string();
}

std::string make_capture_stem(const std::string &ch_name, double mhz) {
  const std::time_t now = std::time(nullptr);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &now);
#else
  localtime_r(&now, &tm);
#endif
  char ts[32];
  std::strftime(ts, sizeof(ts), "%Y%m%d_%H%M%S", &tm);

  std::string clean_ch;
  for (char c : ch_name) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) clean_ch.push_back(c);
  }
  char buf[128];
  if (!clean_ch.empty() && mhz > 0) {
    std::snprintf(buf, sizeof(buf), "fpv_%s_%s_%.0fMHz", ts, clean_ch.c_str(), mhz);
  } else if (mhz > 0) {
    std::snprintf(buf, sizeof(buf), "fpv_%s_%.0fMHz", ts, mhz);
  } else {
    std::snprintf(buf, sizeof(buf), "fpv_%s", ts);
  }
  return buf;
}

bool save_png_rgba(const std::string &path, const uint8_t *rgba, int width, int height, std::string *err) {
  if (!rgba || width <= 0 || height <= 0) {
    if (err) *err = "invalid frame buffer";
    return false;
  }

  // Raw PNG scanlines: 1 filter byte (0 = None) + width * 4 bytes per row.
  const size_t row_bytes = static_cast<size_t>(width) * 4;
  std::vector<uint8_t> raw(static_cast<size_t>(height) * (1 + row_bytes));
  for (int y = 0; y < height; y++) {
    uint8_t *dst = raw.data() + static_cast<size_t>(y) * (1 + row_bytes);
    dst[0] = 0;  // Filter type 0 (None)
    std::memcpy(dst + 1, rgba + static_cast<size_t>(y) * row_bytes, row_bytes);
  }

  uLongf comp_len = compressBound(static_cast<uLong>(raw.size()));
  std::vector<uint8_t> comp(comp_len);
  const int zrc = compress2(comp.data(), &comp_len, raw.data(), static_cast<uLong>(raw.size()), Z_BEST_SPEED);
  if (zrc != Z_OK) {
    if (err) *err = "zlib compress2 failed";
    return false;
  }
  comp.resize(comp_len);

  std::vector<uint8_t> png;
  png.reserve(64 + comp.size());
  static constexpr uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  png.insert(png.end(), kSig, kSig + 8);

  std::vector<uint8_t> ihdr;
  ihdr.reserve(13);
  write_be32(ihdr, static_cast<uint32_t>(width));
  write_be32(ihdr, static_cast<uint32_t>(height));
  ihdr.push_back(8);  // bit depth
  ihdr.push_back(6);  // color type: RGBA
  ihdr.push_back(0);  // compression
  ihdr.push_back(0);  // filter
  ihdr.push_back(0);  // interlace
  append_png_chunk(png, "IHDR", ihdr.data(), ihdr.size());
  append_png_chunk(png, "IDAT", comp.data(), comp.size());
  append_png_chunk(png, "IEND", nullptr, 0);

  std::error_code ec;
  const std::filesystem::path fsp(path);
  if (fsp.has_parent_path()) std::filesystem::create_directories(fsp.parent_path(), ec);

  FILE *f = std::fopen(path.c_str(), "wb");
  if (!f) {
    if (err) *err = "cannot open output file: " + path;
    return false;
  }
  const size_t n = std::fwrite(png.data(), 1, png.size(), f);
  std::fclose(f);
  if (n != png.size()) {
    if (err) *err = "short write to " + path;
    return false;
  }
  return true;
}

namespace {
std::string g_ffmpeg_path_override;
std::string g_ffmpeg_codec_override;
}  // namespace

void set_ffmpeg_path_override(const std::string &path) { g_ffmpeg_path_override = path; }
void set_ffmpeg_codec_override(const std::string &codec) { g_ffmpeg_codec_override = codec; }

uint64_t disk_free_mb(const std::string &path) {
  std::error_code ec;
  std::filesystem::path p = path.empty() ? std::filesystem::current_path(ec) : std::filesystem::path(path);
  if (!std::filesystem::exists(p, ec)) p = p.parent_path();
  const auto sp = std::filesystem::space(p, ec);
  if (ec) return UINT64_MAX;
  return static_cast<uint64_t>(sp.available / (1024ull * 1024ull));
}

std::string find_ffmpeg() {
  if (!g_ffmpeg_path_override.empty() && file_executable(g_ffmpeg_path_override)) return g_ffmpeg_path_override;
  if (const char *env = std::getenv("FPV_FFMPEG"); env && file_executable(env)) return env;
  if (const std::string bundled = find_bundled_ffmpeg(); !bundled.empty()) return bundled;

  // Check PATH
  if (const char *path_env = std::getenv("PATH")) {
    std::stringstream ss(path_env);
    std::string dir;
#ifdef _WIN32
    const char sep = ';';
    const std::string bin = "ffmpeg.exe";
#else
    const char sep = ':';
    const std::string bin = "ffmpeg";
#endif
    while (std::getline(ss, dir, sep)) {
      if (dir.empty()) continue;
      const std::string cand = (std::filesystem::path(dir) / bin).string();
      if (file_executable(cand)) return cand;
    }
  }

  // Common macOS / Unix install paths (important when launched from a .app bundle with minimal PATH)
#ifndef _WIN32
  for (const char *cand : {"/opt/homebrew/bin/ffmpeg", "/usr/local/bin/ffmpeg", "/usr/bin/ffmpeg"}) {
    if (file_executable(cand)) return cand;
  }
#endif
  return {};
}

DvrRecorder::~DvrRecorder() { stop(); }

bool DvrRecorder::start(const std::string &path, int width, int height, int fps, const std::string &aspect,
                        std::string *err) {
  stop();
  if (width <= 0 || height <= 0 || fps <= 0) {
    if (err) *err = "no active video frame to record";
    return false;
  }
  const std::string ffmpeg = find_ffmpeg();
  if (ffmpeg.empty()) {
    if (err) *err = "ffmpeg not found (install with: brew install ffmpeg)";
    return false;
  }

  std::error_code ec;
  const std::filesystem::path fsp(path);
  if (fsp.has_parent_path()) std::filesystem::create_directories(fsp.parent_path(), ec);

  // libx264 handles arbitrary FPV resolutions (720x484/576, 960x720, 1440x1080) cleanly across macOS/Linux/Windows
  // without VideoToolbox session limits; override via FPV_FFMPEG_CODEC if desired (e.g. "-c:v h264_videotoolbox -b:v 8M").
  const char *codec_env = std::getenv("FPV_FFMPEG_CODEC");
  const std::string codec = !g_ffmpeg_codec_override.empty()
                                ? g_ffmpeg_codec_override
                                : ((codec_env && codec_env[0]) ? std::string(codec_env)
                                                               : std::string("-c:v libx264 -preset veryfast -crf 20"));
  const std::string aspect_arg = (aspect == "16:9" || aspect == "4:3") ? (" -aspect " + aspect) : "";

  std::ostringstream cmd;
  cmd << shell_quote(ffmpeg)
      << " -hide_banner -loglevel error -y"
      << " -f rawvideo -pixel_format rgba"
      << " -video_size " << width << "x" << height
      << " -framerate " << fps
      << " -i -"
      << " " << codec
      << " -pix_fmt yuv420p"
      << aspect_arg
      << " -movflags +faststart "
      << shell_quote(path);

#ifdef _WIN32
  // Wrap the whole command in an outer pair of quotes so cmd.exe /c doesn't strip the inner quotes around ffmpeg/path.
  const std::string win_cmd = "\"" + cmd.str() + "\"";
  FILE *pipe = FPV_POPEN(win_cmd.c_str(), "wb");
#else
  FILE *pipe = FPV_POPEN(cmd.str().c_str(), "w");
#endif
  if (!pipe) {
    if (err) *err = "failed to launch ffmpeg";
    return false;
  }

  {
    std::lock_guard<std::mutex> lk(_m);
    _pipe = pipe;
    _w = width;
    _h = height;
    _path = path;
    _last_error.clear();
    _queue.clear();
    _t0 = std::chrono::steady_clock::now();
    _written = 0;
    _dropped = 0;
    _stop_req = false;
    _active = true;
  }
  _worker = std::thread(&DvrRecorder::worker_loop, this);
  return true;
}

void DvrRecorder::stop() {
  {
    std::lock_guard<std::mutex> lk(_m);
    if (!_active.load() && !_worker.joinable()) return;
    _stop_req = true;
  }
  _cv.notify_all();
  if (_worker.joinable()) _worker.join();
  _active = false;
}

void DvrRecorder::push_frame(const uint8_t *rgba, int width, int height) {
  if (!_active.load(std::memory_order_relaxed) || !rgba) return;
  const size_t bytes = static_cast<size_t>(width) * height * 4;
  std::lock_guard<std::mutex> lk(_m);
  if (!_active.load(std::memory_order_relaxed) || _stop_req.load(std::memory_order_relaxed)) return;
  if (width != _w || height != _h) {
    // Video format/resolution changed mid-take: finalize cleanly.
    _last_error = "video size changed; recording finalized";
    _stop_req = true;
    _cv.notify_all();
    return;
  }
  if (_queue.size() >= kMaxQueue) {
    _pool.push_back(std::move(_queue.front()));
    _queue.pop_front();
    _dropped++;
  }
  std::vector<uint8_t> buf;
  if (!_pool.empty()) {
    buf = std::move(_pool.back());
    _pool.pop_back();
  }
  buf.resize(bytes);
  std::memcpy(buf.data(), rgba, bytes);
  _queue.push_back(std::move(buf));
  _cv.notify_one();
}

void DvrRecorder::worker_loop() {
  while (true) {
    std::vector<uint8_t> frame;
    FILE *pipe = nullptr;
    {
      std::unique_lock<std::mutex> lk(_m);
      _cv.wait(lk, [&] { return !_queue.empty() || _stop_req.load(); });
      if (!_queue.empty()) {
        frame = std::move(_queue.front());
        _queue.pop_front();
        pipe = _pipe;
      } else if (_stop_req.load()) {
        break;
      }
    }
    if (pipe && !frame.empty()) {
      const size_t n = std::fwrite(frame.data(), 1, frame.size(), pipe);
      if (n != frame.size()) {
        std::lock_guard<std::mutex> lk(_m);
        _last_error = "ffmpeg pipe write error";
        _stop_req = true;
        break;
      }
      _written++;
      std::lock_guard<std::mutex> lk(_m);
      if (_pool.size() < kMaxQueue) _pool.push_back(std::move(frame));
    }
  }

  FILE *pipe = nullptr;
  {
    std::lock_guard<std::mutex> lk(_m);
    pipe = _pipe;
    _pipe = nullptr;
    _queue.clear();
    _pool.clear();
  }
  if (pipe) {
    std::fflush(pipe);
    const int rc = FPV_PCLOSE(pipe);
    if (rc != 0) {
      std::lock_guard<std::mutex> lk(_m);
      if (_last_error.empty()) _last_error = "ffmpeg exited with status " + std::to_string(rc);
    }
  }
  _active = false;
}

double DvrRecorder::elapsed_s() const {
  if (!_active.load(std::memory_order_relaxed)) return 0.0;
  std::lock_guard<std::mutex> lk(_m);
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - _t0).count();
}

std::string DvrRecorder::current_path() const {
  std::lock_guard<std::mutex> lk(_m);
  return _path;
}

std::string DvrRecorder::last_error() const {
  std::lock_guard<std::mutex> lk(_m);
  return _last_error;
}

std::string build_local_stream_cmd(const std::string &ffmpeg, const std::string &proto, const std::string &url,
                                   int width, int height, int fps, int bitrate_kbps) {
  const char *codec_env = std::getenv("FPV_FFMPEG_CODEC");
  const std::string codec = !g_ffmpeg_codec_override.empty()
                                ? g_ffmpeg_codec_override
                                : ((codec_env && codec_env[0])
                                       ? std::string(codec_env)
                                       : std::string("-c:v libx264 -preset ultrafast -tune zerolatency"));
  const int br = std::clamp(bitrate_kbps, 500, 50000);
  const int gop = std::max(1, fps);
  std::string mux;
  if (proto == "rtsp") mux = "-f rtsp -rtsp_transport tcp";
  else if (proto == "rtmp") mux = "-f flv";
  else mux = "-f mpegts";

  std::ostringstream cmd;
  cmd << shell_quote(ffmpeg)
      << " -hide_banner -loglevel error"
      << " -f rawvideo -pixel_format rgba"
      << " -video_size " << width << "x" << height
      << " -framerate " << fps
      << " -i -"
      << " " << codec
      << " -b:v " << br << "k"
      << " -maxrate " << br << "k"
      << " -bufsize " << br << "k"
      << " -g " << gop
      << " -pix_fmt yuv420p"
      << " " << mux << " "
      << shell_quote(url);
  return cmd.str();
}

LocalStreamer::~LocalStreamer() { stop(); }

bool LocalStreamer::start(const std::string &proto, const std::string &url, int width, int height, int fps,
                          int bitrate_kbps, std::string *err) {
  stop();
  if (width <= 0 || height <= 0 || fps <= 0 || url.empty()) {
    if (err) *err = "invalid local stream parameters";
    return false;
  }
  const std::string ffmpeg = find_ffmpeg();
  if (ffmpeg.empty()) {
    if (err) *err = "ffmpeg not found";
    return false;
  }
  const std::string raw_cmd = build_local_stream_cmd(ffmpeg, proto, url, width, height, fps, bitrate_kbps);
#ifdef _WIN32
  const std::string win_cmd = "\"" + raw_cmd + "\"";
  FILE *pipe = FPV_POPEN(win_cmd.c_str(), "wb");
#else
  FILE *pipe = FPV_POPEN(raw_cmd.c_str(), "w");
#endif
  if (!pipe) {
    if (err) *err = "failed to launch ffmpeg streamer";
    return false;
  }
  {
    std::lock_guard<std::mutex> lk(_m);
    _pipe = pipe;
    _w = width;
    _h = height;
    _url = url;
    _last_error.clear();
    _queue.clear();
    _sent = 0;
    _dropped = 0;
    _stop_req = false;
    _active = true;
  }
  _worker = std::thread(&LocalStreamer::worker_loop, this);
  return true;
}

void LocalStreamer::stop() {
  {
    std::lock_guard<std::mutex> lk(_m);
    if (!_active.load() && !_worker.joinable()) return;
    _stop_req = true;
  }
  _cv.notify_all();
  if (_worker.joinable()) _worker.join();
  _active = false;
}

void LocalStreamer::push_frame(const uint8_t *rgba, int width, int height) {
  if (!_active.load(std::memory_order_relaxed) || !rgba) return;
  const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
  std::lock_guard<std::mutex> lk(_m);
  if (!_active.load(std::memory_order_relaxed) || _stop_req.load(std::memory_order_relaxed)) return;
  if (width != _w || height != _h) {
    _last_error = "video size changed; restarting stream";
    _stop_req = true;
    _cv.notify_all();
    return;
  }
  if (_queue.size() >= kMaxQueue) {
    _pool.push_back(std::move(_queue.front()));
    _queue.pop_front();
    _dropped++;
  }
  std::vector<uint8_t> buf;
  if (!_pool.empty()) {
    buf = std::move(_pool.back());
    _pool.pop_back();
  }
  buf.resize(bytes);
  std::memcpy(buf.data(), rgba, bytes);
  _queue.push_back(std::move(buf));
  _cv.notify_one();
}

void LocalStreamer::worker_loop() {
  while (true) {
    std::vector<uint8_t> frame;
    FILE *pipe = nullptr;
    {
      std::unique_lock<std::mutex> lk(_m);
      _cv.wait(lk, [&] { return !_queue.empty() || _stop_req.load(); });
      if (!_queue.empty()) {
        frame = std::move(_queue.front());
        _queue.pop_front();
        pipe = _pipe;
      } else if (_stop_req.load()) {
        break;
      }
    }
    if (pipe && !frame.empty()) {
      const size_t n = std::fwrite(frame.data(), 1, frame.size(), pipe);
      if (n != frame.size()) {
        std::lock_guard<std::mutex> lk(_m);
        _last_error = "ffmpeg stream pipe write error";
        _stop_req = true;
        break;
      }
      _sent++;
      std::lock_guard<std::mutex> lk(_m);
      if (_pool.size() < kMaxQueue) _pool.push_back(std::move(frame));
    }
  }
  FILE *pipe = nullptr;
  {
    std::lock_guard<std::mutex> lk(_m);
    pipe = _pipe;
    _pipe = nullptr;
    _queue.clear();
    _pool.clear();
  }
  if (pipe) {
    std::fflush(pipe);
    const int rc = FPV_PCLOSE(pipe);
    if (rc != 0) {
      std::lock_guard<std::mutex> lk(_m);
      if (_last_error.empty()) _last_error = "ffmpeg stream exited with status " + std::to_string(rc);
    }
  }
  _active = false;
}

int LocalStreamer::stream_w() const {
  std::lock_guard<std::mutex> lk(_m);
  return _w;
}

int LocalStreamer::stream_h() const {
  std::lock_guard<std::mutex> lk(_m);
  return _h;
}

std::string LocalStreamer::current_url() const {
  std::lock_guard<std::mutex> lk(_m);
  return _url;
}

std::string LocalStreamer::last_error() const {
  std::lock_guard<std::mutex> lk(_m);
  return _last_error;
}

}  // namespace fpv
