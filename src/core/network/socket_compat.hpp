#pragma once

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <sys/types.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <climits>
#include <system_error>
#undef interface // COM macro conflicts with Monero headers
#ifndef SHUT_RDWR
#define SHUT_RDWR SD_BOTH
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace neroshop::sockets {

#ifdef _WIN32
// Keep the existing -1 sentinel without narrowing a pointer-sized SOCKET to int.
using Handle = std::intptr_t;

struct Winsock {
    Winsock() {
        WSADATA data;
        int error = WSAStartup(MAKEWORD(2, 2), &data);
        if (error) throw std::system_error(error, std::system_category(), "WSAStartup");
    }
    ~Winsock() { WSACleanup(); }
};
inline const Winsock winsock;

inline int socket_errno(int error) {
    switch (error) {
        case WSAEWOULDBLOCK:
        case WSAETIMEDOUT:     return EAGAIN; // Receive or send timeout
        case WSAEINTR:         return EINTR;
        case WSAEBADF:
        case WSAENOTSOCK:      return EBADF; // A peer was replaced during select()
        case WSAEACCES:
        case WSAEADDRINUSE:    return EADDRINUSE;
        case WSAENOTCONN:      return ENOTCONN;
        case WSAEMSGSIZE:      return EMSGSIZE;
        case WSAESHUTDOWN:     return EPIPE;
        case WSAECONNABORTED:
        case WSAECONNRESET:    return ECONNRESET;
        case WSAECONNREFUSED:  return ECONNREFUSED;
        case WSAENETUNREACH:   return ENETUNREACH;
        case WSAEHOSTUNREACH:  return EHOSTUNREACH;
        default:               return EIO;
    }
}

inline int result(int value) {
    if (value == SOCKET_ERROR) errno = socket_errno(WSAGetLastError());
    return value;
}

inline Handle socket(int family, int type, int protocol) {
    SOCKET fd = ::socket(family, type, protocol);
    if (fd == INVALID_SOCKET) errno = socket_errno(WSAGetLastError());
    return static_cast<Handle>(fd);
}

inline int close(Handle fd) { return ::closesocket(fd); }

inline int set_nonblocking(Handle fd, bool enabled) {
    u_long mode = enabled;
    return result(::ioctlsocket(fd, FIONBIO, &mode));
}

inline Handle accept(Handle fd, sockaddr* address, socklen_t* length) {
    SOCKET client = ::accept(fd, address, length);
    if (client == INVALID_SOCKET) {
        errno = socket_errno(WSAGetLastError());
        return -1;
    }
    // Winsock inherits the nonblocking mode of the RPC listener.
    if (set_nonblocking(client, false) < 0) {
        ::closesocket(client);
        return -1;
    }
    return static_cast<Handle>(client);
}

inline int bind(Handle fd, const sockaddr* address, socklen_t length) {
    // SO_REUSEADDR on Windows allows another process to take the same port.
    BOOL exclusive = TRUE;
    if (result(::setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                            reinterpret_cast<const char*>(&exclusive), sizeof(exclusive))) < 0) return -1;
    return result(::bind(fd, address, length));
}

inline int connect(Handle fd, const sockaddr* address, socklen_t length) {
    int rc = ::connect(fd, address, length);
    if (rc == SOCKET_ERROR) {
        int error = WSAGetLastError();
        errno = error == WSAEWOULDBLOCK ? EINPROGRESS : socket_errno(error);
    }
    return rc;
}

inline int select(Handle, fd_set* read, fd_set* write, fd_set* except, timeval* timeout) {
    return result(::select(0, read, write, except, timeout));
}

inline int wait(Handle fd, short events, int timeout_ms) {
    WSAPOLLFD pfd{static_cast<SOCKET>(fd), events, 0};
    return result(::WSAPoll(&pfd, 1, timeout_ms));
}

// Stream callers can retry a partial transfer, but a datagram must stay intact.
inline int stream_size(size_t size) {
    return size > INT_MAX ? INT_MAX : static_cast<int>(size);
}

inline int send(Handle fd, const void* data, size_t size, int flags) {
    return result(::send(fd, static_cast<const char*>(data), stream_size(size), flags));
}

inline int recv(Handle fd, void* data, size_t size, int flags) {
    return result(::recv(fd, static_cast<char*>(data), stream_size(size), flags));
}

inline int recv_nowait(Handle fd, void* data, size_t size, int flags = 0) {
    // Recheck under the peer lock in case select() saw a socket that was replaced.
    int ready = wait(fd, POLLIN, 0);
    if (ready == 0) errno = EAGAIN;
    return ready > 0 ? sockets::recv(fd, data, size, flags) : -1;
}

inline int write(Handle fd, const void* data, size_t size) { return sockets::send(fd, data, size, 0); }
inline int read(Handle fd, void* data, size_t size) { return sockets::recv(fd, data, size, 0); }

inline int sendto(Handle fd, const void* data, size_t size, int flags, const sockaddr* address, socklen_t length) {
    if (size > INT_MAX) { errno = EMSGSIZE; return -1; }
    return result(::sendto(fd, static_cast<const char*>(data), static_cast<int>(size), flags, address, length));
}

inline int recvfrom(Handle fd, void* data, size_t size, int flags, sockaddr* address, socklen_t* length) {
    if (size > INT_MAX) { errno = EMSGSIZE; return -1; }
    int rc = ::recvfrom(fd, static_cast<char*>(data), static_cast<int>(size), flags, address, length);
    if (rc == SOCKET_ERROR) {
        int error = WSAGetLastError();
        // An ICMP error for an earlier UDP datagram does not close the socket.
        errno = error == WSAECONNRESET ? EAGAIN : socket_errno(error);
    }
    return rc;
}

inline int setsockopt(Handle fd, int level, int option, const timeval* time, socklen_t) {
    DWORD ms = time->tv_sec * 1000 + time->tv_usec / 1000;
    return result(::setsockopt(fd, level, option, reinterpret_cast<const char*>(&ms), sizeof(ms)));
}

inline int getsockopt(Handle fd, int level, int option, int* value, socklen_t* length) {
    int rc = result(::getsockopt(fd, level, option, reinterpret_cast<char*>(value), length));
    if (option == SO_ERROR) {
        if (rc < 0) *value = errno;
        else if (*value) *value = socket_errno(*value);
    }
    return rc;
}

#else
using Handle = int;
using ::accept;
using ::bind;
using ::close;
using ::connect;
using ::getsockopt;
using ::read;
using ::recv;
using ::recvfrom;
using ::select;
using ::send;
using ::sendto;
using ::setsockopt;
using ::socket;
using ::write;

inline int wait(Handle fd, short events, int timeout_ms) {
    pollfd pfd{fd, events, 0};
    return ::poll(&pfd, 1, timeout_ms);
}

inline ssize_t recv_nowait(Handle fd, void* data, size_t size, int flags = 0) {
    return ::recv(fd, data, size, flags | MSG_DONTWAIT);
}
#endif

inline bool selectable(Handle fd) {
#ifdef _WIN32
    return fd >= 0; // Winsock limits the number of entries, not the handle value.
#else
    return fd >= 0 && fd < FD_SETSIZE;
#endif
}

} // namespace neroshop::sockets
