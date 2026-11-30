#pragma once

#define XML_NS 1
#define XML_GE 0
#define XML_CONTEXT_BYTES 1024

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define BYTEORDER 4321
#else
#define BYTEORDER 1234
#endif

#ifndef _WIN32
#define XML_DEV_URANDOM 1
#endif
