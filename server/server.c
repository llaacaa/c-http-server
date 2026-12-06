#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT 8080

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

        char request[4096];
        ssize_t n = recv(client_fd, request, sizeof request - 1, 0);
        if (n > 0) {
            request[n] = '\0';
            printf("----- request -----\n%s", request);
        }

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
        send(client_fd, response, len, 0);
        close(client_fd);
    }
}