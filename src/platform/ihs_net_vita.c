/*
 * ihslib UDP + IP address backend for PS Vita, on top of SceNet.
 *
 * The POSIX backend can't be reused as-is: SO_RCVTIMEO takes a plain int of
 * microseconds on Vita, and errors come back as return codes, not errno.
 */
#include "ihs_udp.h"
#include "ihs_buffer.h"
#include "ihs_thread.h"
#include "ihslib/net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/net/net.h>

/* Receive buffer sizes to ask for, largest first: a keyframe arrives as a burst of packets */
static const int ReceiveBufferSizes[] = {1024 * 1024, 512 * 1024, 256 * 1024};

static struct {
    unsigned packets, bytes, errors;
    int receiveBuffer;
} NetStats;

void IHS_VitaNetStats(unsigned *packets, unsigned *bytes, unsigned *errors, int *receiveBuffer) {
    *packets = NetStats.packets;
    *bytes = NetStats.bytes;
    *errors = NetStats.errors;
    *receiveBuffer = NetStats.receiveBuffer;
    NetStats.packets = 0;
    NetStats.bytes = 0;
    NetStats.errors = 0;
}

struct IHS_UDPSocket {
    int fd;
    IHS_Mutex *mutex;
};

IHS_UDPSocket *IHS_UDPSocketOpen(bool broadcast) {
    IHS_UDPSocket *s = calloc(1, sizeof(IHS_UDPSocket));
    s->mutex = IHS_MutexCreate();
    s->fd = sceNetSocket("ihs_udp", SCE_NET_AF_INET, SCE_NET_SOCK_DGRAM, SCE_NET_IPPROTO_UDP);
    if (s->fd < 0) {
        /* Receive reports the failure, which ends the worker cleanly. */
        return s;
    }
    if (broadcast) {
        int opt = 1;
        sceNetSetsockopt(s->fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_BROADCAST, &opt, sizeof(opt));
    }
    for (size_t i = 0; i < sizeof(ReceiveBufferSizes) / sizeof(ReceiveBufferSizes[0]); i++) {
        int rcvbuf = ReceiveBufferSizes[i];
        if (sceNetSetsockopt(s->fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVBUF, &rcvbuf, sizeof(rcvbuf)) == 0) break;
    }
    /* What the socket actually ended up with, for the log */
    int actual = 0;
    unsigned int actualLen = sizeof(actual);
    if (sceNetGetsockopt(s->fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVBUF, &actual, &actualLen) < 0) actual = -1;
    NetStats.receiveBuffer = actual;
    return s;
}

void IHS_UDPSocketClose(IHS_UDPSocket *s) {
    if (s->fd >= 0) {
        sceNetSocketClose(s->fd);
    }
    IHS_MutexDestroy(s->mutex);
    free(s);
}

int IHS_UDPSocketReceive(IHS_UDPSocket *s, IHS_UDPPacket *packet) {
    if (s->fd < 0) return -1;
    SceNetSockaddrIn sender;
    unsigned int senderLen = sizeof(sender);
    memset(&sender, 0, sizeof(sender));
    IHS_BufferEnsureMaxSize(&packet->buffer, 2048);
    int len = sceNetRecvfrom(s->fd, IHS_BufferPointer(&packet->buffer), IHS_BufferMaxSize(&packet->buffer), 0,
                             (SceNetSockaddr *) &sender, &senderLen);
    if (len <= 0) {
        if (len == 0 || len == (int) SCE_NET_ERROR_EAGAIN || len == (int) SCE_NET_ERROR_ETIMEDOUT ||
            len == (int) SCE_NET_ERROR_EINTR) {
            return 0;
        }
        NetStats.errors++;
        return -1;
    }
    NetStats.packets++;
    NetStats.bytes += (unsigned) len;
    packet->buffer.size = len;
    packet->address.ip.family = IHS_IPAddressFamilyIPv4;
    memcpy(packet->address.ip.v4.data, &sender.sin_addr, 4);
    packet->address.port = sceNetNtohs(sender.sin_port);
    return 1;
}

bool IHS_UDPSocketSend(IHS_UDPSocket *s, const IHS_UDPPacket *packet) {
    if (s->fd < 0 || packet->address.ip.family != IHS_IPAddressFamilyIPv4) return false;
    SceNetSockaddrIn addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = SCE_NET_AF_INET;
    addr.sin_port = sceNetHtons(packet->address.port);
    memcpy(&addr.sin_addr, packet->address.ip.v4.data, 4);
    IHS_MutexLock(s->mutex);
    bool ret = sceNetSendto(s->fd, IHS_BufferPointer(&packet->buffer), packet->buffer.size, 0,
                            (const SceNetSockaddr *) &addr, sizeof(addr)) > 0;
    IHS_MutexUnlock(s->mutex);
    return ret;
}

bool IHS_UDPSocketSetBlocking(IHS_UDPSocket *s, bool blocking) {
    if (s->fd < 0) return false;
    int nbio = blocking ? 0 : 1;
    return sceNetSetsockopt(s->fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_NBIO, &nbio, sizeof(nbio)) == 0;
}

bool IHS_UDPSocketSetRecvTimeout(IHS_UDPSocket *s, uint32_t timeoutUs) {
    if (s->fd < 0) return false;
    int timeout = (int) timeoutUs;
    return sceNetSetsockopt(s->fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0;
}

bool IHS_IPAddressFromString(IHS_IPAddress *address, const char *str) {
    if (strchr(str, ':') != NULL) {
        return false;
    }
    if (sceNetInetPton(SCE_NET_AF_INET, str, address->v4.data) != 1) {
        return false;
    }
    address->family = IHS_IPAddressFamilyIPv4;
    return true;
}

char *IHS_IPAddressToString(const IHS_IPAddress *address) {
    char buf[48];
    if (address->family == IHS_IPAddressFamilyIPv4) {
        snprintf(buf, sizeof(buf), "%u.%u.%u.%u", address->v4.data[0], address->v4.data[1], address->v4.data[2],
                 address->v4.data[3]);
    } else {
        snprintf(buf, sizeof(buf), "(ipv6)");
    }
    return strdup(buf);
}
