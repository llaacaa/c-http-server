#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define PORT 8080
#define MAX_REQUEST 8192

ssize_t read_request(int fd, char *buf, size_t cap) {
    size_t total = 0;

    while (total < cap - 1) {
        if (cap == 0) return -1;
        ssize_t n = recv(fd, buf + total, cap - 1 - total, 0);

        if (n < 0) {
            perror("recv");
            return 0;
        }
        if (n == 0) {
            printf("client hung up\n");
            return 0;
        }

        total += n;
        buf[total] = '\0';
        printf("  recv() got %zd bytes (total %zu)\n", n, total);

        if (strstr(buf, "\r\n\r\n") != NULL) {
            return total;
        }
    }
    return -1;
}

int send_all(int fd, const char *buf, size_t len) {
    size_t sent = 0;

    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            perror("send");
            return -1;
        }
        sent += n;
    }
    return 0;
}

int main(void) {
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket");
        return 1;
    }

    /*
    Preventing Adress already in use when you restart
    a server shortly after stopping it
    */
    int yes = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    /*
    bind() works for IPv4, IPv6 and other kinds of address
    so it takes a pointer to a generic struct sockaddr
    */

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("bind");
        return 1;
    }

    if (listen(server_fd, 10) < 0) {
        perror("listen");
        return 1;
    }
    printf("Listening on http:localhost:%d\n", PORT);

    for (;;) {
        int client_fd = accept(server_fd, NULL, NULL);
        if (client_fd < 0) {
            perror("accept");
            continue;
        }

        struct timeval timeout = {0};
        timeout.tv_sec = 5;
        setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                   sizeof timeout);

        char request[MAX_REQUEST];
        ssize_t n = read_request(client_fd, request, sizeof request);

        if (n == 0) {
            close(client_fd);
            continue;
        }
        if (n < 0) {
            const char *too_big =
                "HTTP/1.1 431 Request Header Fields Too Large\r\n"
                "Content-Length: 0\r\n"
                "Connection: close\r\n"
                "\r\n";
            send_all(client_fd, too_big, strlen(too_big));
            close(client_fd);
            continue;
        }

        printf("----- request (%zd bytes) -----\n%s", n, request);

        const char *body = "Hello from my C server!\n";
        char response[1024];
        int len = snprintf(response, sizeof response,
                           "HTTP/1.1 200 OK\r\n"
                           "Content-Type: text/plain\r\n"
                           "Content-Length: %zu\r\n"
                           "Connection: close\r\n"
                           "\r\n"
                           "%s",
                           strlen(body), body);
        send_all(client_fd, response, len);
        close(client_fd);
    }
}