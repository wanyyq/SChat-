#pragma once
#include <winsock2.h>

// Plain HTTP socket wrapper (no TLS).
struct NetConn {
    SOCKET s;
    CRITICAL_SECTION wlock;
};

NetConn* net_accept(SOCKET s);                          // wrap accepted socket; null on failure
int net_read(NetConn* c, char* buf, int len);           // bytes read, 0 = closed, -1 = error/timeout
int net_write(NetConn* c, const char* buf, int len);    // all bytes or -1
void net_close(NetConn* c);                             // closesocket + free
