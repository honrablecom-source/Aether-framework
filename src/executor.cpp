#include "executor.h"
#include <winsock2.h>
#include <ws2tcpip.h>

static bool EnsureWinsock() {
    static bool ready = [] {
        WSADATA w{};
        return WSAStartup(MAKEWORD(2, 2), &w) == 0;
    }();
    return ready;
}

static SOCKET ConnectTimeout(const char* host, uint16_t port, int ms) {
    if (!EnsureWinsock()) return INVALID_SOCKET;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return INVALID_SOCKET;
    u_long nonblocking = 1;
    ioctlsocket(s, FIONBIO, &nonblocking);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) { closesocket(s); return INVALID_SOCKET; }

    connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    fd_set writeSet;
    fd_set errorSet;
    FD_ZERO(&writeSet);
    FD_ZERO(&errorSet);
    FD_SET(s, &writeSet);
    FD_SET(s, &errorSet);
    timeval tv{ ms / 1000, (ms % 1000) * 1000 };
    int selected = select(0, nullptr, &writeSet, &errorSet, &tv);
    if (selected <= 0 || FD_ISSET(s, &errorSet)) { closesocket(s); return INVALID_SOCKET; }

    u_long blocking = 0;
    ioctlsocket(s, FIONBIO, &blocking);
    DWORD recvTimeout = 2000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&recvTimeout), sizeof(recvTimeout));
    return s;
}

bool ExecLua(uint16_t port, const std::string& lua, std::string& error) {
    SOCKET s = ConnectTimeout("127.0.0.1", port, 1500);
    if (s == INVALID_SOCKET) { error = "connect failed, module is not listening"; return false; }

    uint32_t len = static_cast<uint32_t>(lua.size());
    unsigned char header[4] = {
        static_cast<unsigned char>((len >> 24) & 0xFF),
        static_cast<unsigned char>((len >> 16) & 0xFF),
        static_cast<unsigned char>((len >> 8) & 0xFF),
        static_cast<unsigned char>(len & 0xFF),
    };
    if (send(s, reinterpret_cast<const char*>(header), 4, 0) != 4) {
        error = "send header failed";
        closesocket(s);
        return false;
    }
    size_t offset = 0;
    while (offset < lua.size()) {
        int sent = send(s, lua.data() + offset, static_cast<int>(lua.size() - offset), 0);
        if (sent <= 0) { error = "send body failed"; closesocket(s); return false; }
        offset += static_cast<size_t>(sent);
    }

    char reply[512];
    recv(s, reply, sizeof(reply), 0);
    closesocket(s);
    return true;
}

bool ProbePort(uint16_t port) {
    SOCKET s = ConnectTimeout("127.0.0.1", port, 350);
    if (s == INVALID_SOCKET) return false;
    closesocket(s);
    return true;
}
