// host shim of the (patched) Arduino Ethernet library - TCP / UDP over POSIX sockets, only what the firmware uses.
//
// Environment:
//   CE_HOST   - IP of the CE host: the discovery broadcast is sent to it instead (unicast). The host answers to the
//               sender's IP, port 7201 - only one emulated device per machine can listen there.
//   CE_IP     - own IP to report (default: the first non-loopback IPv4 address)
#ifndef __ETHERNET_SHIM_H__
#define __ETHERNET_SHIM_H__

#include <Arduino.h>

#define MAX_SOCK_NUM 4

enum EthernetLinkStatus {
    Unknown,
    LinkON,
    LinkOFF
};

enum EthernetHardwareStatus {
    EthernetNoHardware,
    EthernetW5100,
    EthernetW5200,
    EthernetW5500,
    EthernetW5100S,
    EthernetW6100
};

class EthernetClass {
public:
    void init(uint8_t sspin = 10) { (void) sspin; }
    int begin(uint8_t* mac, unsigned long timeout = 60000, unsigned long responseTimeout = 4000);
    int maintain(void) { return 0; }        // DHCP_CHECK_NONE
    EthernetLinkStatus linkStatus(void) { return LinkON; }
    EthernetHardwareStatus hardwareStatus(void) { return EthernetW6100; }
    IPAddress localIP(void) { return ip_; }
    IPAddress subnetMask(void) { return mask_; }
    static uint8_t socketStatusOf(uint8_t s) { (void) s; return 0; }

private:
    IPAddress ip_;
    IPAddress mask_;
};

extern EthernetClass Ethernet;

class EthernetClient {
public:
    EthernetClient() {}     // no destructor closing the socket - globals, and core 0 still runs while the process exits

    int connect(const char* host, uint16_t port);
    int connect(IPAddress ip, uint16_t port) { return connect(ip.toString().c_str(), port); }
    uint8_t connected(void);
    int available(void);
    int read(void);
    int read(uint8_t* buf, size_t size);
    size_t write(uint8_t b) { return write(&b, 1); }
    size_t write(const uint8_t* buf, size_t size);
    void stop(void);
    void setNoDelay(bool) {}
    uint8_t getSocketNumber() const { return (fd_ >= 0) ? (uint8_t) (fd_ % MAX_SOCK_NUM) : MAX_SOCK_NUM; }

private:
    int fd_ = -1;
};

class EthernetUDP {
public:
    EthernetUDP() {}

    uint8_t begin(uint16_t port);
    void stop(void);
    int beginPacket(const char* host, uint16_t port);
    int beginPacket(IPAddress ip, uint16_t port) { return beginPacket(ip.toString().c_str(), port); }
    size_t write(const uint8_t* buf, size_t size);
    size_t write(uint8_t b) { return write(&b, 1); }
    int endPacket(void);
    int parsePacket(void);
    int read(uint8_t* buf, size_t size);
    int read(void);
    IPAddress remoteIP(void) { return remoteIp_; }
    uint8_t getSocketNumber() const { return (fd_ >= 0) ? (uint8_t) (fd_ % MAX_SOCK_NUM) : MAX_SOCK_NUM; }

private:
    int fd_ = -1;
    uint8_t txBuf_[1500];
    size_t txLen_ = 0;
    uint32_t txIp_ = 0;     // network order
    uint16_t txPort_ = 0;
    uint8_t rxBuf_[1500];
    size_t rxLen_ = 0;
    size_t rxPos_ = 0;
    IPAddress remoteIp_;
};

#endif
