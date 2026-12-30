// libwiieth's lwIP settings: IPv4, DHCP, TCP/UDP sockets, threads on libogc LWP (sys_arch.c). Socket fds start at
// 1000 (WIIETH_FD_BASE) so netx.c can tell them from IOS (Wi-Fi) sockets. Sized for throughput rather than RAM
// (MEM_SIZE 512 KiB plus the pools below).
// Copyright (c) 2026 Mitchell Vizensky. SPDX-License-Identifier: MIT
#ifndef LWIPOPTS_H
#define LWIPOPTS_H

#define NO_SYS                          0
#define SYS_LIGHTWEIGHT_PROT            1
#define LWIP_TCPIP_CORE_LOCKING         1
#define LWIP_TCPIP_CORE_LOCKING_INPUT   1
#define LWIP_SOCKET                     1
#define LWIP_NETCONN                    1
#define LWIP_COMPAT_SOCKETS             0
#define LWIP_POSIX_SOCKETS_IO_NAMES     0
#define LWIP_SOCKET_OFFSET              1000
#define LWIP_SOCKET_POLL                0
#define LWIP_SO_RCVTIMEO                1
#define LWIP_SO_SNDTIMEO                1
#define SO_REUSE                        1
#define LWIP_ERRNO_STDINCLUDE           1
#define LWIP_TIMEVAL_PRIVATE            0

#define LWIP_IPV4                       1
#define LWIP_IPV6                       0
#define LWIP_ARP                        1
#define LWIP_ETHERNET                   1
#define LWIP_ICMP                       1
#define LWIP_RAW                        0
#define LWIP_IGMP                       0
#define LWIP_DHCP                       1
#define LWIP_DHCP_DOES_ACD_CHECK        0
#define LWIP_ACD                        0
#define LWIP_AUTOIP                     0
#define LWIP_DNS                        0
#define LWIP_UDP                        1
#define LWIP_TCP                        1
#define LWIP_NETIF_HOSTNAME             1
#define LWIP_NETIF_STATUS_CALLBACK      1
#define LWIP_NETIF_LINK_CALLBACK        1
#define LWIP_STATS                      1
#define LWIP_STATS_LARGE                1
#define MIB2_STATS                      1
#define MEM_STATS                       1
#define LWIP_STATS_DISPLAY              0
#define LWIP_CHKSUM_ALGORITHM           3
#define LWIP_CHECKSUM_ON_COPY           1

#define MEM_ALIGNMENT                   4
#define MEM_SIZE                        (1024 * 1024)
#define MEMP_NUM_PBUF                   64
#define PBUF_POOL_SIZE                  384
#define MEMP_NUM_TCP_PCB                10
#define MEMP_NUM_TCP_PCB_LISTEN         4
#define MEMP_NUM_UDP_PCB                6
#define MEMP_NUM_NETCONN                16
#define MEMP_NUM_TCP_SEG                768
#define MEMP_NUM_NETBUF                 32
#define MEMP_NUM_TCPIP_MSG_INPKT        256
#define TCP_MSS                         1460
#define TCP_WND                         (144 * TCP_MSS)
#define TCP_WND_UPDATE_THRESHOLD        (4 * TCP_MSS)
#define LWIP_TCP_SACK_OUT                1
#define TCP_SND_BUF                     (192 * TCP_MSS)
#define TCP_SNDLOWAT                    (16 * TCP_MSS)
#define TCP_SND_QUEUELEN                (4 * TCP_SND_BUF / TCP_MSS)
#define LWIP_WND_SCALE                  1
#define LWIP_TCP_KEEPALIVE              1
#define TCP_RCV_SCALE                   2

#define TCPIP_THREAD_NAME               "tcpip"
#define TCPIP_THREAD_STACKSIZE          (32 * 1024)
#define TCPIP_THREAD_PRIO               64
#define TCPIP_MBOX_SIZE                 256
#define DEFAULT_THREAD_STACKSIZE        (16 * 1024)
#define DEFAULT_THREAD_PRIO             50
#define DEFAULT_RAW_RECVMBOX_SIZE       16
#define DEFAULT_UDP_RECVMBOX_SIZE       16
#define DEFAULT_TCP_RECVMBOX_SIZE       256
#define DEFAULT_ACCEPTMBOX_SIZE         8

#endif
