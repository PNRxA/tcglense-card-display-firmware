#include "http_body.h"

namespace tcge {

BodyReader::BodyReader(int status, long long contentLength, bool chunked, BodySink& sink) : sink_(sink) {
  if ((status >= 100 && status < 200) || status == 204 || status == 304) {
    phase_ = Phase::Done;
  } else if (chunked) {
    phase_ = Phase::ChunkSize;
  } else if (contentLength >= 0) {
    left_ = (uint64_t)contentLength;
    phase_ = left_ == 0 ? Phase::Done : Phase::Sized;
  } else {
    untilClose_ = true;
    phase_ = Phase::UntilClose;
  }
}

size_t BodyReader::want(size_t max) const {
  if (finished()) return 0;
  return phase_ == Phase::Sized && left_ < max ? (size_t)left_ : max;
}

void BodyReader::closed() {
  if (!finished()) phase_ = phase_ == Phase::UntilClose ? Phase::Done : Phase::Failed;
}

void BodyReader::chunkHeaderDone() {
  if (digits_ == 0) return fail();
  emptyLine_ = true;
  phase_ = left_ == 0 ? Phase::Trailer : Phase::ChunkData;
}

void BodyReader::feed(const uint8_t* p, size_t n) {
  while (n > 0) {
    switch (phase_) {
      case Phase::Done:
        extra_ = true;
        return;
      case Phase::Failed:
        return;
      case Phase::UntilClose:
        if (!sink_.write(p, n)) fail();
        return;
      case Phase::Sized:
      case Phase::ChunkData: {
        const size_t k = left_ < n ? (size_t)left_ : n;
        if (!sink_.write(p, k)) return fail();
        p += k;
        n -= k;
        left_ -= k;
        if (left_ == 0) phase_ = phase_ == Phase::Sized ? Phase::Done : Phase::ChunkEnd;
        continue;
      }
      default:
        break;
    }
    // The framing around chunks, a character at a time.
    const char c = (char)*p++;
    n--;
    switch (phase_) {
      case Phase::ChunkSize: {
        const int d = c >= '0' && c <= '9'   ? c - '0'
                      : c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                             : -1;
        if (d >= 0) {
          left_ = left_ * 16 + (uint64_t)d;
          if (++digits_ > 8) return fail();
        } else if (c == '\n') {
          chunkHeaderDone();
        } else if (c == '\r' || c == ';' || c == ' ' || c == '\t') {
          phase_ = Phase::ChunkExtension;
        } else {
          return fail();
        }
        break;
      }
      case Phase::ChunkExtension:
        if (c == '\n') chunkHeaderDone();
        break;
      case Phase::ChunkEnd:
        if (c == '\n') {
          left_ = 0;
          digits_ = 0;
          phase_ = Phase::ChunkSize;
        } else if (c != '\r') {
          return fail();
        }
        break;
      case Phase::Trailer:
        if (c == '\n') {
          if (emptyLine_) phase_ = Phase::Done;
          emptyLine_ = true;
        } else if (c != '\r') {
          emptyLine_ = false;
        }
        break;
      default:
        break;
    }
  }
}

bool readBody(BodyReader& body, ByteSource& src, uint32_t timeoutMs) {
  uint8_t buf[512];
  const uint64_t t0 = src.nowMs();
  while (!body.finished()) {
    if (src.nowMs() - t0 >= timeoutMs) {
      body.fail();
      break;
    }
    const int n = src.read(buf, body.want(sizeof(buf)));
    if (n > 0)
      body.feed(buf, (size_t)n);
    else if (n < 0)
      body.closed();
    else
      src.idle();
  }
  return body.reusable();
}

}  // namespace tcge
