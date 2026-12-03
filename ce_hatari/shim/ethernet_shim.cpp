// host shim of the Arduino Ethernet library - see include/Ethernet.h
#include <Ethernet.h>

#include <set>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

void debug(const char *fmt, ...);

extern std::set<int>& hostSocketFds;

EthernetClass Ethernet;

static IPAddress ipFromNet(uint32_t netOrder)
{
    uint32_t h = ntohl(netOrder);
    return IPAddress(h >> 24, h >> 16, h >> 8, h);
}

static void setNonBlocking(int fd)
{
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
}

static bool resolveIp(const char* host, uint32_t* netOrder)
{
    struct in_addr a;
    if(inet_pton(AF_INET, host, &a) == 1) {
        *netOrder = a.s_addr;
        return true;
    }

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    if(getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        return false;
    }

    *netOrder = ((struct sockaddr_in*) res->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(res);
    return true;
}

//--------------------------------------------------------
// own IP: CE_IP, or the first non-loopback IPv4 address, or 127.0.0.1
int EthernetClass::begin(uint8_t* mac, unsigned long timeout, unsigned long responseTimeout)
{
    (void) mac; (void) timeout; (void) responseTimeout;

    ip_ = IPAddress(127, 0, 0, 1);
    mask_ = IPAddress(255, 0, 0, 0);

    const char* envIp = getenv("CE_IP");
    struct ifaddrs* ifs = NULL;

    if(getifaddrs(&ifs) == 0) {
        for(struct ifaddrs* i = ifs; i; i = i->ifa_next) {
            if(!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask) {
                continue;
            }

            uint32_t a = ((struct sockaddr_in*) i->ifa_addr)->sin_addr.s_addr;
            uint32_t m = ((struct sockaddr_in*) i->ifa_netmask)->sin_addr.s_addr;
            IPAddress ip = ipFromNet(a);

            bool wanted = envIp ? (strcmp(ip.toString().c_str(), envIp) == 0) : (ip[0] != 127);
            if(wanted) {
                ip_ = ip;
                mask_ = ipFromNet(m);
                break;
            }
        }
        freeifaddrs(ifs);
    }

    return 1;
}

//--------------------------------------------------------
int EthernetClient::connect(const char* host, uint16_t port)
{
    stop();

    uint32_t ip;
    if(!resolveIp(host, &ip)) {
        return 0;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0) {
        return 0;
    }

    setNonBlocking(fd);

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = ip;
    sa.sin_port = htons(port);

    int r = ::connect(fd, (struct sockaddr*) &sa, sizeof(sa));
    if(r < 0 && errno == EINPROGRESS) {             // wait at most 1 s, as the W6100 would
        struct pollfd p = { fd, POLLOUT, 0 };
        if(poll(&p, 1, 1000) == 1) {
            int err = 0;
            socklen_t len = sizeof(err);
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
            r = (err == 0) ? 0 : -1;
        }
    }

    if(r != 0) {
        close(fd);
        return 0;
    }

    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    fd_ = fd;
    hostSocketFds.insert(fd_);
    return 1;
}

int EthernetClient::available(void)
{
    if(fd_ < 0) {
        return 0;
    }

    int n = 0;
    if(ioctl(fd_, FIONREAD, &n) < 0) {
        return 0;
    }
    return n;
}

// as Arduino: connected while the socket is open, or while there are still received data to read
uint8_t EthernetClient::connected(void)
{
    if(fd_ < 0) {
        return 0;
    }

    if(available() > 0) {
        return 1;
    }

    uint8_t b;
    ssize_t r = recv(fd_, &b, 1, MSG_PEEK | MSG_DONTWAIT);
    if(r == 0) {                                                // closed by host
        return 0;
    }
    if(r < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {      // error
        return 0;
    }
    return 1;
}

int EthernetClient::read(void)
{
    uint8_t b;
    return (read(&b, 1) == 1) ? b : -1;
}

int EthernetClient::read(uint8_t* buf, size_t size)
{
    if(fd_ < 0) {
        return -1;
    }

    ssize_t r = recv(fd_, buf, size, MSG_DONTWAIT);
    return (r < 0) ? -1 : (int) r;
}

size_t EthernetClient::write(const uint8_t* buf, size_t size)
{
    if(fd_ < 0) {
        return 0;
    }

    size_t done = 0;
    uint32_t start = millis();

    while(done < size) {
        ssize_t r = send(fd_, buf + done, size - done, MSG_NOSIGNAL | MSG_DONTWAIT);

        if(r > 0) {
            done += r;
            continue;
        }

        if(r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if(millis() - start > 3000) {
                break;
            }
            struct pollfd p = { fd_, POLLOUT, 0 };
            poll(&p, 1, 100);
            continue;
        }

        break;      // error
    }

    return done;
}

void EthernetClient::stop(void)
{
    if(fd_ >= 0) {
        hostSocketFds.erase(fd_);
        close(fd_);
        fd_ = -1;
    }
}

//--------------------------------------------------------
uint8_t EthernetUDP::begin(uint16_t port)
{
    stop();

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if(fd < 0) {
        return 0;
    }

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons(port);

    if(bind(fd, (struct sockaddr*) &sa, sizeof(sa)) < 0) {
        debug("EthernetUDP::begin - bind to port %d failed: %s\n", port, strerror(errno));
        close(fd);
        return 0;
    }

    setNonBlocking(fd);
    fd_ = fd;
    hostSocketFds.insert(fd_);
    return 1;
}

void EthernetUDP::stop(void)
{
    if(fd_ >= 0) {
        hostSocketFds.erase(fd_);
        close(fd_);
        fd_ = -1;
    }
}

int EthernetUDP::beginPacket(const char* host, uint16_t port)
{
    const char* ceHost = getenv("CE_HOST");     // known host - unicast instead of the broadcast
    if(ceHost && *ceHost) {
        host = ceHost;
    }

    txLen_ = 0;
    txPort_ = port;
    return resolveIp(host, &txIp_) ? 1 : 0;
}

size_t EthernetUDP::write(const uint8_t* buf, size_t size)
{
    size_t n = MIN(size, sizeof(txBuf_) - txLen_);
    memcpy(txBuf_ + txLen_, buf, n);
    txLen_ += n;
    return n;
}

int EthernetUDP::endPacket(void)
{
    if(fd_ < 0) {
        return 0;
    }

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = txIp_;
    sa.sin_port = htons(txPort_);

    ssize_t r = sendto(fd_, txBuf_, txLen_, 0, (struct sockaddr*) &sa, sizeof(sa));
    return (r == (ssize_t) txLen_) ? 1 : 0;
}

int EthernetUDP::parsePacket(void)
{
    rxLen_ = rxPos_ = 0;

    if(fd_ < 0) {
        return 0;
    }

    struct sockaddr_in sa;
    socklen_t saLen = sizeof(sa);
    ssize_t r = recvfrom(fd_, rxBuf_, sizeof(rxBuf_), MSG_DONTWAIT, (struct sockaddr*) &sa, &saLen);
    if(r <= 0) {
        return 0;
    }

    rxLen_ = r;
    remoteIp_ = ipFromNet(sa.sin_addr.s_addr);
    return (int) r;
}

int EthernetUDP::read(uint8_t* buf, size_t size)
{
    size_t n = MIN(size, rxLen_ - rxPos_);
    memcpy(buf, rxBuf_ + rxPos_, n);
    rxPos_ += n;
    return (int) n;
}

int EthernetUDP::read(void)
{
    uint8_t b;
    return (read(&b, 1) == 1) ? b : -1;
}
