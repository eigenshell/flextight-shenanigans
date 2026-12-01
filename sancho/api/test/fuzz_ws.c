/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "fuzz_require.h"
#include "sc_ws.h"

static bool is_known_opcode(sc_ws_opcode opcode) {
  switch(opcode) {
    case SC_WS_TEXT:
    case SC_WS_BINARY:
    case SC_WS_CLOSE:
    case SC_WS_PING:
    case SC_WS_PONG:
      return true;
  }
  return false;
}

static bool parse_until_more_or_closed(sc_ws_reader* reader) {
  for(;;) {
    sc_ws_frame frame;
    switch(sc_ws_parse(reader, &frame)) {
      case SC_WS_PARSE_FRAME:
        fuzz_require(frame.length <= SC_WS_UP_PAYLOAD_MAX,
                     "a frame's payload fits its buffer");
        fuzz_require(frame.payload[frame.length] == 0,
                     "a frame's payload is ended for text use");
        fuzz_require(is_known_opcode(frame.opcode),
                     "a parsed frame has a known opcode");
        if(frame.opcode >= SC_WS_CLOSE) {
          fuzz_require(frame.length <= SC_WS_CONTROL_PAYLOAD_MAX,
                       "a control frame stays within 125 bytes");
        }
        fuzz_require(reader->used <= SC_WS_UP_BUFFER,
                     "the reader keeps no more than its buffer");
        break;
      case SC_WS_PARSE_MORE:
        return true;
      case SC_WS_PARSE_TOO_BIG:
      case SC_WS_PARSE_BAD:
        return false;
    }
  }
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if(size == 0) return 0;
  size_t chunk_bytes = data[0] > 0 ? data[0] : size;
  const uint8_t* bytes = data + 1;
  size_t length = size - 1;
  sc_ws_reader reader;
  sc_ws_reader_init(&reader);
  size_t at = 0;
  while(at < length) {
    size_t room = 0;
    uint8_t* space = sc_ws_reader_space(&reader, &room);
    fuzz_require(room > 0,
                 "a reader waiting for more always has room for more");
    size_t piece = length - at;
    if(piece > chunk_bytes) piece = chunk_bytes;
    if(piece > room) piece = room;
    memcpy(space, bytes + at, piece);
    sc_ws_reader_add(&reader, piece);
    at += piece;
    if(parse_until_more_or_closed(&reader) == false) return 0;
  }
  return 0;
}
