#include "lae/chunk_reader.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>

namespace lae {

uint64_t file_size(const std::string& path) {
  struct stat st {};
  if (::stat(path.c_str(), &st) != 0) {
    throw std::runtime_error("cannot stat " + path + ": " + std::strerror(errno));
  }
  return static_cast<uint64_t>(st.st_size);
}

ChunkReader::ChunkReader(const std::string& path, uint64_t begin, uint64_t end, size_t buffer_size)
    : file_pos_(begin), line_pos_(begin), end_(end), buf_(buffer_size < 4096 ? 4096 : buffer_size) {
  fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd_ < 0) throw std::runtime_error("cannot open " + path + ": " + std::strerror(errno));
#ifdef POSIX_FADV_SEQUENTIAL
  ::posix_fadvise(fd_, static_cast<off_t>(begin), 0, POSIX_FADV_SEQUENTIAL);
#endif
  if (begin > 0 && begin < end) {
    // Start one byte early: if that byte is '\n', the line at `begin` is ours.
    file_pos_ = line_pos_ = begin - 1;
    std::string_view partial;
    next_line(partial);  // discard the line (or bare '\n') owned by the previous range
    consumed_ = 0;
  }
}

ChunkReader::~ChunkReader() {
  if (fd_ >= 0) ::close(fd_);
}

bool ChunkReader::refill() {
  if (eof_) return false;
  if (head_ > 0) {
    // Slide the incomplete line to the front of the buffer.
    std::memmove(buf_.data(), buf_.data() + head_, tail_ - head_);
    tail_ -= head_;
    head_ = 0;
  }
  if (tail_ == buf_.size()) buf_.resize(buf_.size() * 2);  // line longer than the buffer
  for (;;) {
    const ssize_t n = ::pread(fd_, buf_.data() + tail_, buf_.size() - tail_, static_cast<off_t>(file_pos_));
    if (n < 0) {
      if (errno == EINTR) continue;
      throw std::runtime_error(std::string("read failed: ") + std::strerror(errno));
    }
    if (n == 0) {
      eof_ = true;
      return false;
    }
    tail_ += static_cast<size_t>(n);
    file_pos_ += static_cast<uint64_t>(n);
    return true;
  }
}

bool ChunkReader::next_line(std::string_view& line) {
  if (line_pos_ >= end_) return false;
  size_t scan_from = head_;
  for (;;) {
    const char* base = buf_.data();
    const void* nl = std::memchr(base + scan_from, '\n', tail_ - scan_from);
    if (nl) {
      const size_t nl_idx = static_cast<size_t>(static_cast<const char*>(nl) - base);
      line = std::string_view(base + head_, nl_idx - head_);
      const size_t len = nl_idx + 1 - head_;
      head_ = nl_idx + 1;
      line_pos_ += len;
      consumed_ += len;
      return true;
    }
    const size_t pending = tail_ - head_;
    if (!refill()) {
      if (pending == 0) return false;
      // Final line without a trailing newline.
      line = std::string_view(buf_.data() + head_, tail_ - head_);
      line_pos_ += line.size();
      consumed_ += line.size();
      head_ = tail_;
      return true;
    }
    scan_from = head_ + pending;
  }
}

}  // namespace lae
