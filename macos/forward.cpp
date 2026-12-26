// Forward a dedicated external TCP listener to a loopback-only TLS gateway.
#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <iostream>
#include <string_view>
#include <thread>

using namespace std;
using namespace chrono;
static atomic_uint clients=0;

static int port(string_view text) {
    int value=0;
    auto result=from_chars(text.data(),text.data()+text.size(),value);
    if (result.ec!=errc() || result.ptr!=text.data()+text.size() || value<1024 || value>65535)
        return 0;
    return value;
}

static void relay(int incoming,int target) {
    int local=socket(AF_INET,SOCK_STREAM,0);
    sockaddr_in dst{};
    dst.sin_family=AF_INET;
    dst.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    dst.sin_port=htons(target);
    if (local>=0 && connect(local,reinterpret_cast<sockaddr*>(&dst),sizeof dst)==0) {
        pollfd sockets[]={{incoming,POLLIN,0},{local,POLLIN,0}};
        timeval timeout{4,0};
        for (auto& fd:sockets) setsockopt(fd.fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof timeout);
        array<char,16384> data;
        auto end=steady_clock::now()+seconds(30);
        const int peers[]={local,incoming};
        bool live=true;
        while (live && steady_clock::now()<end) {
            int ready=poll(sockets,2,8000);
            if (ready<0 && errno==EINTR) continue;
            if (ready<=0) break;
            for (int i=0;i<2 && live;++i) {
                if (!sockets[i].revents) continue;
                auto length=recv(sockets[i].fd,data.data(),data.size(),0);
                if (length<0 && errno==EINTR) continue;
                if (length<0) {live=false;break;}
                if (!length) {
                    // Relay FIN only in this direction. The peer can still reply.
                    shutdown(peers[i],SHUT_WR);
                    sockets[i].fd=-1;
                    live=sockets[1-i].fd>=0;
                    continue;
                }
                for (ssize_t sent=0;sent<length;) {
                    auto n=send(peers[i],data.data()+sent,length-sent,0);
                    if (n<0 && errno==EINTR) continue;
                    if (n<=0) {live=false;break;}
                    sent+=n;
                }
            }
        }
    }
    if (local>=0) close(local);
    close(incoming);
    --clients;
}

int main(int argc,char** argv) {
    if ((argc!=3 && argc!=4) || !port(argv[1]) || !port(argv[2]) || port(argv[1])==port(argv[2])) return 2;
    signal(SIGPIPE,SIG_IGN);
    int listener=socket(AF_INET6,SOCK_STREAM,0);
    int ipv6=argc==4, reuse=1;
    sockaddr_in6 bind_to{};
    bind_to.sin6_family=AF_INET6;
    bind_to.sin6_port=htons(port(argv[1]));
    if (ipv6 && (inet_pton(AF_INET6,argv[3],&bind_to.sin6_addr)!=1 ||
        IN6_IS_ADDR_UNSPECIFIED(&bind_to.sin6_addr) || IN6_IS_ADDR_V4MAPPED(&bind_to.sin6_addr))) return 2;
    if (listener<0 || setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&reuse,sizeof reuse) ||
        setsockopt(listener,IPPROTO_IPV6,IPV6_V6ONLY,&ipv6,sizeof ipv6) ||
        ::bind(listener,reinterpret_cast<sockaddr*>(&bind_to),sizeof bind_to) || listen(listener,48)) {
        perror("exclusive TCP listener");
        return 1;
    }
    for (;;) {
        int fd=accept(listener,nullptr,nullptr);
        if (fd<0 && errno==EINTR) continue;
        if (fd<0) return 1;
        if (clients>=48) { close(fd);continue; }
        ++clients;
        thread(relay,fd,port(argv[2])).detach();
    }
}
