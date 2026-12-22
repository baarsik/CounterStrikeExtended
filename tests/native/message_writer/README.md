Compiles every actual `BufferWriter` method unchanged from the owning
`common/parsemsg.cpp` tail. Reader methods are outside this component. The whole
owning production translation unit must compile separately.

The message corpus checks exact empty/string/mixed-field bytes, sticky overflow,
used lengths and untouched guards across all small capacities. A separate
controlled `strlen` seam reports native lengths near 2/4 GiB and `SIZE_MAX` without
allocating large strings; the real transfer must reject those before narrowing or
adding a terminator. Ordinary corpus cases use the real strlen and all transfers
use real strcpy. No socket, provider or game executes. Equal corpus digests across
architectures are component evidence, not external-server acceptance.

A second executable extracts the engine's `SZ_GetSpace`, `SZ_Print` and
`MSG_ReadBitString` bodies unchanged from `engine/common.cpp` (with the
`sizebuf_t` definition from `engine/common.h`) over a controlled byte-wise bit
source. It checks that printing to an empty sizebuf never touches the byte before
it, that a following print replaces the terminator, and that bit strings longer
than the 8192-byte buffer are truncated while the whole string and terminator are
still consumed, so the next string stays in sync.

A third executable extracts the engine's bit writer, `MSG_ReadFloat`,
`MSG_ReadBuf` and `COM_AddExtension` bodies. Random bit sequences run against an
independent bit list in buffers of 1 to 64 bytes: the bytes and sizes must match
when the message fits, the overflow flag must be set when it does not, and no
byte outside the buffer may change. The readers must report a bad read instead of
reading past the end of the message.

Configure with CMake/Ninja in Release/Debug. Set
`CSE_MESSAGE_WRITER_SANITIZERS=ON` for the native sanitizer fixture.
