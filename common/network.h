#ifndef DATASUS_NETWORK_H
#define DATASUS_NETWORK_H

#include <stddef.h>
#include <stdint.h>

int tcp_listen(const char *host, uint16_t port, int backlog);
int tcp_connect(const char *host, uint16_t port,
                const char *origem, uint16_t porta_origem);
int parse_endpoint(const char *text, char *host, size_t host_size,
                   uint16_t *port);

#endif
