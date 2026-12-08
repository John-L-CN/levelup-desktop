/* getifaddrs()/freeifaddrs() for Android < 24 (API 21..23).
 *
 * libjuice (ICE host candidates) and usrsctp (local interface discovery) need
 * these symbols, but bionic only exports them from API 24 on. This file provides
 * them with the classic SIOCGIFCONF ioctl for IPv4 plus /proc/net/if_inet6 for
 * IPv6, which covers ICE host candidate gathering.
 *
 * It is compiled for every Android build; on API >= 24 it simply shadows the
 * platform implementation with equivalent behaviour.
 */
#include "getifaddrs_decl.h"

#if defined(__ANDROID__) && (!defined(__ANDROID_API__) || __ANDROID_API__ < 24)

#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

struct ifa_node {
    struct ifaddrs ifa;
    struct sockaddr_storage addr;
    struct sockaddr_storage mask;
    char name[IFNAMSIZ];
};

static struct ifa_node* ifa_node_new(struct ifaddrs** head, struct ifaddrs** tail,
                                     const char* name) {
    struct ifa_node* node = (struct ifa_node*)calloc(1, sizeof(*node));
    if (node == NULL) {
        return NULL;
    }
    snprintf(node->name, sizeof(node->name), "%s", name);
    node->ifa.ifa_name = node->name;
    node->ifa.ifa_next = NULL;

    if (*tail != NULL) {
        (*tail)->ifa_next = &node->ifa;
    } else {
        *head = &node->ifa;
    }
    *tail = &node->ifa;
    return node;
}

static void ifa_set_inet(struct ifa_node* node, const struct sockaddr_in* addr,
                         const struct sockaddr_in* mask) {
    struct sockaddr_in* sa = (struct sockaddr_in*)&node->addr;
    *sa = *addr;
    node->ifa.ifa_addr = (struct sockaddr*)sa;

    struct sockaddr_in* sm = (struct sockaddr_in*)&node->mask;
    *sm = *mask;
    node->ifa.ifa_netmask = (struct sockaddr*)sm;
}

static int append_inet6(struct ifaddrs** head, struct ifaddrs** tail) {
    FILE* fp = fopen("/proc/net/if_inet6", "r");
    if (fp == NULL) {
        return 0;  /* IPv6 unavailable: keep whatever we already collected */
    }

    char line[256];
    while (fgets(line, sizeof(line), fp) != NULL) {
        char hex[33];
        unsigned ifindex = 0;
        unsigned prefixlen = 0;
        unsigned scope = 0;
        unsigned flags = 0;
        char dev[IFNAMSIZ];
        if (sscanf(line, "%32s %x %x %x %x %15s", hex, &ifindex, &prefixlen, &scope,
                   &flags, dev) != 6) {
            continue;
        }

        struct ifa_node* node = ifa_node_new(head, tail, dev);
        if (node == NULL) {
            fclose(fp);
            return -1;
        }
        node->ifa.ifa_flags = flags;

        struct sockaddr_in6* sa = (struct sockaddr_in6*)&node->addr;
        sa->sin6_family = AF_INET6;
        sa->sin6_scope_id = (scope == 0x20 || scope == 0x10) ? ifindex : 0;
        for (int i = 0; i < 16; ++i) {
            char pair[3] = {hex[i * 2], hex[i * 2 + 1], 0};
            sa->sin6_addr.s6_addr[i] = (unsigned char)strtoul(pair, NULL, 16);
        }
        node->ifa.ifa_addr = (struct sockaddr*)sa;

        struct sockaddr_in6* sm = (struct sockaddr_in6*)&node->mask;
        sm->sin6_family = AF_INET6;
        memset(sm->sin6_addr.s6_addr, 0, sizeof(sm->sin6_addr.s6_addr));
        unsigned bits = prefixlen > 128u ? 128u : prefixlen;
        for (unsigned i = 0; i < bits / 8u; ++i) {
            sm->sin6_addr.s6_addr[i] = 0xFF;
        }
        if (bits % 8u != 0) {
            sm->sin6_addr.s6_addr[bits / 8u] =
                (unsigned char)(0xFF << (8u - (bits % 8u)));
        }
        node->ifa.ifa_netmask = (struct sockaddr*)sm;
    }

    fclose(fp);
    return 0;
}

int getifaddrs(struct ifaddrs** list_ptr) {
    if (list_ptr == NULL) {
        errno = EINVAL;
        return -1;
    }
    *list_ptr = NULL;

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }

    struct ifconf ifc;
    char buffer[4096];
    memset(&ifc, 0, sizeof(ifc));
    ifc.ifc_len = (int)sizeof(buffer);
    ifc.ifc_buf = buffer;
    if (ioctl(fd, SIOCGIFCONF, &ifc) < 0) {
        close(fd);
        return -1;
    }

    struct ifaddrs* head = NULL;
    struct ifaddrs* tail = NULL;
    const int count = ifc.ifc_len / (int)sizeof(struct ifreq);
    for (int i = 0; i < count; ++i) {
        struct ifreq req;
        memset(&req, 0, sizeof(req));
        memcpy(&req, &ifc.ifc_req[i], sizeof(req));

        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        memcpy(&addr, &req.ifr_addr, sizeof(addr));
        if (addr.sin_family != AF_INET) {
            continue;
        }

        unsigned flags = 0;
        struct ifreq flag_req;
        memset(&flag_req, 0, sizeof(flag_req));
        memcpy(flag_req.ifr_name, req.ifr_name, IFNAMSIZ);
        if (ioctl(fd, SIOCGIFFLAGS, &flag_req) == 0) {
            flags = (unsigned)flag_req.ifr_flags;
        }

        struct sockaddr_in mask;
        memset(&mask, 0, sizeof(mask));
        mask.sin_family = AF_INET;
        struct ifreq mask_req;
        memset(&mask_req, 0, sizeof(mask_req));
        memcpy(mask_req.ifr_name, req.ifr_name, IFNAMSIZ);
        if (ioctl(fd, SIOCGIFNETMASK, &mask_req) == 0) {
            memcpy(&mask, &mask_req.ifr_addr, sizeof(mask));
        }

        struct ifa_node* node = ifa_node_new(&head, &tail, req.ifr_name);
        if (node == NULL) {
            close(fd);
            freeifaddrs(head);
            return -1;
        }
        node->ifa.ifa_flags = flags;
        ifa_set_inet(node, &addr, &mask);
    }

    close(fd);

    if (append_inet6(&head, &tail) != 0) {
        freeifaddrs(head);
        return -1;
    }

    *list_ptr = head;
    return 0;
}

void freeifaddrs(struct ifaddrs* ptr) {
    while (ptr != NULL) {
        struct ifaddrs* next = ptr->ifa_next;
        free(ptr);
        ptr = next;
    }
}

#endif /* __ANDROID__ && __ANDROID_API__ < 24 */
