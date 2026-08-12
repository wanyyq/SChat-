#include "net.h"
#include <windows.h>

NetConn* net_accept(SOCKET s) {
    NetConn* c = new NetConn();
    c->s = s;
    InitializeCriticalSection(&c->wlock);
    return c;
}

int net_read(NetConn* c, char* buf, int len) {
    for (;;) {
        int n = recv(c->s, buf, len, 0);
        if (n > 0) return n;
        if (n == 0) return 0;
        int e = WSAGetLastError();
        if (e == WSAEWOULDBLOCK || e == WSAETIMEDOUT) return -1;
        return -1;
    }
}

int net_write(NetConn* c, const char* buf, int len) {
    EnterCriticalSection(&c->wlock);
    int off = 0;
    while (off < len) {
        int n = send(c->s, buf + off, len - off, 0);
        if (n <= 0) {
            LeaveCriticalSection(&c->wlock);
            return -1;
        }
        off += n;
    }
    LeaveCriticalSection(&c->wlock);
    return off;
}

void net_close(NetConn* c) {
    if (!c) return;
    closesocket(c->s);
    DeleteCriticalSection(&c->wlock);
    delete c;
}
