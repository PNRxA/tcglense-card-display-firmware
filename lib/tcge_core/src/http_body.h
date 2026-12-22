// Reading an HTTP/1.1 response body off a kept-alive connection: whether there
// is one, where it ends, and when to stop waiting for it. Pure, so the firmware
// and the host simulator share it and the unit tests cover it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <string>

#include "platform.h"

namespace tcge {

// Where a body ends (RFC 9112, section 6.3).
class BodyReader {
 public:
  // `contentLength` < 0 = no such header. `chunked` wins over it. A 1xx, 204 or
  // 304 never has a body, whatever its headers say - and a 204 usually has no
  // Content-Length, so "read until the end" would wait for the server to hang up.
  BodyReader(int status, long long contentLength, bool chunked, BodySink& sink);

  bool finished() const { return phase_ == Phase::Done || phase_ == Phase::Failed; }
  bool complete() const { return phase_ == Phase::Done; }
  // Complete, and the connection is at the start of the next response.
  bool reusable() const { return complete() && !untilClose_ && !extra_; }

  // At most this many bytes should be read next; 0 once finished.
  size_t want(size_t max) const;
  void feed(const uint8_t* data, size_t n);  // raw bytes, as they came
  void closed();                             // the server closed the connection
  void fail() { phase_ = Phase::Failed; }

 private:
  enum class Phase { Sized, UntilClose, ChunkSize, ChunkExtension, ChunkData, ChunkEnd, Trailer, Done, Failed };
  void chunkHeaderDone();
  BodySink& sink_;
  Phase phase_ = Phase::Done;
  uint64_t left_ = 0;  // Sized / ChunkData: bytes to come; ChunkSize: the number so far
  int digits_ = 0;     // ChunkSize
  bool emptyLine_ = true;  // Trailer
  bool untilClose_ = false;
  bool extra_ = false;
};

// One connection, as readBody() needs it.
class ByteSource {
 public:
  virtual ~ByteSource() = default;
  // Never blocks for long: > 0 = bytes read, 0 = nothing yet, < 0 = closed.
  virtual int read(uint8_t* buf, size_t max) = 0;
  virtual uint64_t nowMs() = 0;
  virtual void idle() = 0;  // nothing yet: wait a little
};

// Read the body to its end, for at most `timeoutMs` in all: not per read, so
// neither a silent nor a dripping server can hold the caller. Returns
// body.reusable(); on false, drop the connection.
bool readBody(BodyReader& body, ByteSource& src, uint32_t timeoutMs);

// Collects a small text body; refuses more than `max` bytes.
class StringSink : public BodySink {
 public:
  StringSink(std::string& out, size_t max) : out_(out), max_(max) {}
  bool write(const uint8_t* data, size_t n) override {
    if (n > max_ - out_.size()) return false;
    out_.append((const char*)data, n);
    return true;
  }

 private:
  std::string& out_;
  size_t max_;
};

}  // namespace tcge
