#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lae {

// Buffered, line-oriented reader over the byte range [begin, end) of a file.
//
// Ownership rule used to split a file between workers without overlap or
// gaps: a reader yields exactly the lines whose first byte lies in
// [begin, end). A line that starts inside the range but runs past `end` is
// read to completion; a partial line at `begin` belongs to the previous range
// and is skipped.
class ChunkReader {
 public:
  ChunkReader(const std::string& path, uint64_t begin, uint64_t end, size_t buffer_size = 1 << 20);
  ~ChunkReader();
  ChunkReader(const ChunkReader&) = delete;
  ChunkReader& operator=(const ChunkReader&) = delete;

  // Returns false at the end of the range. The view is valid until the next call.
  bool next_line(std::string_view& line);

  uint64_t bytes_consumed() const { return consumed_; }

 private:
  bool refill();

  int fd_ = -1;
  uint64_t file_pos_;   // next offset to read from the file
  uint64_t line_pos_;   // file offset of buf_[head_]
  uint64_t end_;
  uint64_t consumed_ = 0;
  std::vector<char> buf_;
  size_t head_ = 0;
  size_t tail_ = 0;
  bool eof_ = false;
};

// Size of a file in bytes; throws std::runtime_error on failure.
uint64_t file_size(const std::string& path);

}  // namespace lae
