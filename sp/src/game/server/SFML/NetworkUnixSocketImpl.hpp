#ifndef SFML_SOCKETIMPL_HPP
#define SFML_SOCKETIMPL_HPP

#include "include/SFML/Socket.hpp"
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

namespace sf
{
namespace priv
{
class SocketImpl
{
public :
    typedef socklen_t AddrLength;

    static sockaddr_in createAddress(Uint32 address, unsigned short port);
    static SocketHandle invalidSocket();
    static void close(SocketHandle sock);
    static void setBlocking(SocketHandle sock, bool block);
    static Socket::Status getErrorStatus();
};

} // namespace priv
} // namespace sf

#endif // SFML_SOCKETIMPL_HPP
