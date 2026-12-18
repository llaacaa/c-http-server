#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define PORT "8080"
#define MAX_REQUEST 8192
#define PUBLIC_DIR "public"
#define MAX_HEADERS 32
#define MAX_BODY 1024
#define IDLE_SECONDS 5

struct header {
    char name[64];
    char value[1024];
};

struct request {
    char method[16];
    char target[2048];
    char version[16];
    struct header headers[MAX_HEADERS];
    size_t header_count;
};

struct route {
    const char *path;
    const char *content_type;
    const char *body;
};

const struct route routes[] = {
    {"/hello", "text/plain; charset=utf-8", "Hello from my C server!\n"},
};

const char *NOT_FOUND_PAGE =
    "<!DOCTYPE html>\n"
    "<html><head><meta charset=\"utf-8\"><title>Not Found</title></head>\n"
    "<body><h1>404 Not Found</h1>\n"
    "<p>There is no page at that path. <a href=\"/\">Go home</a></p>\n"
    "</body></html>\n";

#define NUM_ROUTES (sizeof routes / sizeof routes[0])

const struct route *find_route(const char *path) {
    for (size_t i = 0; i < NUM_ROUTES; i++) {
        if (strcmp(routes[i].path, path) == 0) {
            return &routes[i];
        }
    }
    return NULL;
}

int is_known_method(const char *method) {
    const char *known[] = {"GET",     "HEAD",    "POST",  "PUT",  "DELETE",
                           "CONNECT", "OPTIONS", "TRACE", "PATCH"};
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (strcmp(method, known[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

struct mime_type {
    const char *extenstion;
    const char *content_type;
};

const struct mime_type mime_types[] = {
    {".html", "text/html; charset=utf-8"},
    {".css", "text/css; charset=utf-8"},
    {".js", "text/javascript; charset=utf-8"},
    {".txt", "text/plain; charset=utf-8"},
    {".json", "application/json"},
    {".png", "image/png"},
    {".jpg", "image/jpeg"},
    {".jpeg", "image/jpeg"},
    {".svg", "image/svg+xml"},
    {".ico", "image/vnd.microsoft.icon"},
};

#define NUM_MIME_TYPE (sizeof mime_types / sizeof mime_types[0])

const char *content_type_for(const char *path) {
    const char *dot = strrchr(path, '.');
    if (dot != NULL) {
        for (size_t i = 0; i < NUM_MIME_TYPE; i++) {
            if (strcmp(dot, mime_types[i].extenstion) == 0) {
                return mime_types[i].content_type;
            }
        }
    }

    return "application/octet-steam";
}

int copy_part(char *dst, size_t dst_size, const char *start, const char *end) {
    size_t len = end - start;
    if (len >= dst_size) {
        return -1;
    }

    memcpy(dst, start, len);
    dst[len] = '\0';
    return 0;
}

int parse_request_line(const char *buf, struct request *req) {
    const char *line_end = strstr(buf, "\r\n");
    if (line_end == NULL) {
        return 400;
    }

    const char *sp1 = memchr(buf, ' ', line_end - buf);
    if (sp1 == NULL || sp1 == buf) {
        return 400;
    }

    const char *target = sp1 + 1;
    const char *sp2 = memchr(target, ' ', line_end - target);
    if (sp2 == NULL || sp2 == target) {
        return 400;
    }

    const char *version = sp2 + 1;
    if (line_end - version != 8 || memcmp(version, "HTTP/", 5) != 0 ||
        version[5] < '0' || version[5] > '9' || version[6] != '.' ||
        version[7] < '0' || version[7] > '9') {
        return 400;
    }
    if (version[5] != '1') {
        return 505;
    }

    if (copy_part(req->method, sizeof req->method, buf, sp1) < 0) {
        return 501;
    }
    if (copy_part(req->target, sizeof req->target, target, sp2) < 0) {
        return 414;
    }

    copy_part(req->version, sizeof req->version, version, line_end);

    return 0;
}

ssize_t read_request(int fd, char *buf, size_t cap, size_t *total) {
    buf[*total] = '\0';

    for (;;) {
        char *end = strstr(buf, "\r\n\r\n");
        if (end != NULL) {
            size_t header_len = (end - buf) + 4;
            printf(" headers: %zu bytes, extra bytes already read: %zu\n",
                   header_len, *total - header_len);
            return header_len;
        }
        if (*total >= cap - 1) {
            return -1;
        }

        ssize_t n = recv(fd, buf + *total, cap - 1 - *total, 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                printf("  idle for %d seconds\n", IDLE_SECONDS);
            } else {
                perror("recv");
            }
            return 0;
        }
        if (n == 0) {
            printf("  client hung up\n");
            return 0;
        }

        *total += n;
        buf[*total] = '\0';
        printf("  recv() got %zd bytes (total %zu)\n", n, *total);
    }
}

int read_body(int fd, const char *buf, size_t header_len, size_t total,
              char *body, size_t length) {
    size_t have = total - header_len;
    if (have > length) {
        have = length;
    }
    memcpy(body, buf + header_len, have);

    while (have < length) {
        ssize_t n = recv(fd, body + have, length - have, 0);
        if (n <= 0) {
            return -1;
        }
        have += n;
    }
    return 0;
}

const char *get_header(const struct request *req, const char *name) {
    for (size_t i = 0; i < req->header_count; i++) {
        if (strcasecmp(req->headers[i].name, name) == 0) {
            return req->headers[i].value;
        }
    }
    return NULL;
}

size_t count_headers(const struct request *req, const char *name) {
    size_t count = 0;
    for (size_t i = 0; i < req->header_count; i++) {
        if (strcasecmp(req->headers[i].name, name) == 0) {
            count++;
        }
    }
    return count;
}

int parse_content_length(const char *text, size_t *out) {
    if (*text == '\0') {
        return -1;
    }
    size_t value = 0;
    for (const char *p = text; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') {
            return -1;
        }
        if (value <= MAX_BODY) {
            value = value * 10 + (*p - '0');
        }
    }
    *out = value;
    return 0;
}

int parse_headers(const char *buf, struct request *req) {
    req->header_count = 0;
    const char *line = strstr(buf, "\r\n") + 2;

    for (;;) {
        const char *line_end = strstr(line, "\r\n");
        if (line_end == NULL) {
            return 400;
        }
        if (line_end == line) {
            return 0;
        }
        if (req->header_count == MAX_HEADERS) {
            return 431;
        }

        const char *colon = memchr(line, ':', line_end - line);
        if (colon == NULL || colon == line) {
            return 400;
        }

        if (memchr(line, ' ', colon - line) != NULL ||
            memchr(line, '\t', colon - line) != NULL) {
            return 400;
        }

        const char *value = colon + 1;
        const char *value_end = line_end;

        while (value < value_end && (*value == ' ' || *value == '\t')) {
            value++;
        }
        while (value_end > value &&
               (*(value_end - 1) == ' ' || *(value_end - 1) == '\t')) {
            value_end--;
        }

        struct header *h = &req->headers[req->header_count];
        if (copy_part(h->name, sizeof h->name, line, colon) < 0 ||
            copy_part(h->value, sizeof h->value, value, value_end) < 0) {
            return 431;
        }

        req->header_count++;
        line = line_end + 2;
    }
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

const char *status_text(int code) {
    switch (code) {
    case 200:
        return "200 OK";
    case 301:
        return "301 Moved Permanently";
    case 400:
        return "400 Bad Request";
    case 403:
        return "403 Forbidden";
    case 404:
        return "404 Not Found";
    case 405:
        return "405 Method Not Allowed";
    case 413:
        return "413 Content Too Large";
    case 414:
        return "414 URI Too Long";
    case 431:
        return "431 Request Header Fields Too Large";
    case 501:
        return "501 Not Implemented";
    case 505:
        return "505 HTTP Version Not Supported";
    default:
        return "500 Internal Server Error";
    }
}

int send_full_response(int fd, int code, const char *content_type,
                       const char *extra_headers, const char *body,
                       int include_body, int keep) {
    char response[4096];
    int len =
        snprintf(response, sizeof response,
                 "HTTP/1.1 %s\r\n"
                 "Content-Type: %s\r\n"
                 "Content-Length: %zu\r\n"
                 "%s"
                 "%s"
                 "\r\n"
                 "%s",
                 status_text(code), content_type, strlen(body), extra_headers,
                 keep ? "" : "Connection: close\r\n", include_body ? body : "");

    if (len < 0 || (size_t)len >= sizeof response) {
        return -1;
    }
    return send_all(fd, response, len);
}

int send_response(int fd, int code, const char *body) {
    return send_full_response(fd, code, "text/plain; charset=utf-8", "", body,
                              1, 0);
}

int open_public_file(const char *url_path) {
    char disk_path[4096];
    int len =
        snprintf(disk_path, sizeof disk_path, "%s%s", PUBLIC_DIR, url_path);
    if (len < 0 || (size_t)len >= sizeof disk_path) {
        return -1;
    }

    int fd = open(disk_path, O_RDONLY);
    if (fd < 0) {
        return -1;
    }

    struct stat info;
    if (fstat(fd, &info) < 0 || !S_ISREG(info.st_mode)) {
        close(fd);
        return -1;
    }

    return fd;
}

int send_file(int client_fd, int file_fd, const char *content_type,
              int include_body, int keep) {
    struct stat info;
    if (fstat(file_fd, &info) < 0) {
        return -1;
    }

    char headers[512];
    int len = snprintf(headers, sizeof headers,
                       "HTTP/1.1 200 OK\r\n"
                       "Content-Type: %s\r\n"
                       "Content-Length: %lld\r\n"
                       "%s"
                       "\r\n",
                       content_type, (long long)info.st_size,
                       keep ? "" : "Connection: close\r\n");
    if (len < 0 || (size_t)len >= sizeof headers) {
        return -1;
    }
    if (send_all(client_fd, headers, len) < 0) {
        return -1;
    }
    if (!include_body) {
        return 0;
    }

    char chunk[4096];
    ssize_t got;
    while ((got = read(file_fd, chunk, sizeof chunk)) > 0) {
        if (send_all(client_fd, chunk, got) < 0) {
            return -1;
        }
    }
    return got < 0 ? -1 : 0;
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

int form_decode(const char *src, char *dst, size_t dst_size) {
    size_t out = 0;
    for (size_t i = 0; src[i] != '\0'; i++) {
        if (out + 1 >= dst_size) {
            return -1;
        }
        if (src[i] == '+') {
            dst[out++] = ' ';
        } else if (src[i] == '%') {
            int high = hex_value(src[i + 1]);
            int low = high < 0 ? -1 : hex_value(src[i + 2]);
            if (low < 0) {
                return -1;
            }
            dst[out++] = (char)(high * 16 + low);
            i += 2;
        } else {
            dst[out++] = src[i];
        }
    }
    dst[out] = '\0';
    return 0;
}

int list_contains(const char *list, const char *option) {
    size_t option_len = strlen(option);
    const char *p = list;

    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == ',') {
            p++;
        }
        if (*p == '\0') {
            return 0;
        }

        const char *start = p;
        while (*p != '\0' && *p != ',' && *p != ' ' && *p != '\t') {
            p++;
        }
        if ((size_t)(p - start) == option_len &&
            strncasecmp(start, option, option_len) == 0) {
            return 1;
        }
    }
}

int wants_keep_alive(const struct request *req) {
    for (size_t i = 0; i < req->header_count; i++) {
        if (strcasecmp(req->headers[i].name, "Connection") == 0 &&
            list_contains(req->headers[i].value, "close")) {
            return 0;
        }
    }
    return strcmp(req->version, "HTTP/1.0") != 0;
}

int handle_request(int client_fd, char *request, size_t *total) {
    ssize_t n = read_request(client_fd, request, MAX_REQUEST, total);

    if (n == 0) {
        return 0;
    }
    if (n < 0) {
        send_response(client_fd, 431, "Request headers too large\n");
        return 0;
    }

    struct request req;
    int status = parse_request_line(request, &req);
    if (status != 0) {
        printf(" bad request line -> %s\n", status_text(status));
        send_response(client_fd, status,
                      "Your request line was not valid HTTP/1.x\n");
        return 0;
    }

    printf("%s %s %s\n", req.method, req.target, req.version);

    status = parse_headers(request, &req);
    if (status != 0) {
        printf(" -> %s (headers)\n", status_text(status));
        send_response(client_fd, status, "Invalid header fields\n");
        return 0;
    }
    for (size_t i = 0; i < req.header_count; i++) {
        printf(" [%s] = [%s]\n", req.headers[i].name, req.headers[i].value);
    }

    size_t host_count = count_headers(&req, "Host");
    if (host_count > 1 ||
        (host_count == 0 && strcmp(req.version, "HTTP/1.0") != 0)) {
        printf(" -> 400 (Host)\n");
        send_response(client_fd, 400, "Missing or duplicate Host header\n");
        return 0;
    }

    if (count_headers(&req, "Transfer-Encoding") > 0) {
        printf(" -> 501 (Transfer-Encoding)\n");
        send_response(client_fd, 501, "Transfer-Encoding is not supported\n");
        return 0;
    }

    size_t content_length = 0;
    size_t length_count = count_headers(&req, "Content-Length");
    if (length_count > 1 ||
        (length_count == 1 &&
         parse_content_length(get_header(&req, "Content-Length"),
                              &content_length) < 0)) {
        printf(" -> 400 (Content-Length)\n");
        send_response(client_fd, 400, "Invalid Content-Length\n");
        return 0;
    }
    if (content_length > MAX_BODY) {
        printf(" -> 413\n");
        send_response(client_fd, 413, "Body too large\n");
        return 0;
    }

    char path[2048];

    const char *question_mark = strchr(req.target, '?');
    const char *query = "";
    if (question_mark != NULL) {
        // Has a '?'
        copy_part(path, sizeof path, req.target, question_mark);
        query = question_mark + 1;
    } else {
        // Doesn't have query parameters
        snprintf(path, sizeof(path), "%s", req.target);
    }

    printf("path: %s query: %s\n", path, query);

    if (!is_known_method(req.method)) {
        send_response(client_fd, 501, "Unknown method\n");
        return 0;
    }

    int is_get = strcmp(req.method, "GET") == 0;
    int is_head = strcmp(req.method, "HEAD") == 0;

    char body[MAX_BODY + 1];
    if (read_body(client_fd, request, n, *total, body, content_length) < 0) {
        printf("  -> body never arrived, closing\n");
        return 0;
    }

    body[content_length] = '\0';

    size_t used = n + content_length;
    if (used < *total) {
        memmove(request, request + used, *total - used);
        *total -= used;
    } else {
        *total = 0;
    }
    int keep = wants_keep_alive(&req);

    if (strcmp(path, "/echo") == 0) {
        if (strcmp(req.method, "POST") != 0) {
            printf("  -> 405 Method Not Allowed\n");
            send_full_response(client_fd, 405, "text/plain; charset=utf-8",
                               "Allow: POST\r\n", "Method not allowed\n",
                               !is_head, keep);
            return keep;
        }

        char decoded[MAX_BODY + 1];
        if (form_decode(body, decoded, sizeof decoded) < 0) {
            send_response(client_fd, 400, "Bad %-escape in body\n");
            return 0;
        }
        char reply[2 * MAX_BODY + 100];
        snprintf(reply, sizeof reply, "You sent %zu bytes:\n%s\nDecoded:\n%s\n",
                 content_length, body, decoded);

        printf("  -> 200 OK (echo)\n");
        send_full_response(client_fd, 200, "text/plain; charset=utf-8", "",
                           reply, 1, keep);
        return keep;
    }

    const int trailing_slash =
        strlen(path) > 1 && path[strlen(path) - 1] == '/';

    char correct_path[2048];
    int status_code = 200;
    char extra_headers[2060] = {0};

    if (trailing_slash) {
        // 301 Moved Permanently case
        copy_part(correct_path, sizeof correct_path, path,
                  path + strlen(path) - 1);
        status_code = 301;
        snprintf(extra_headers, sizeof extra_headers, "Location: %s\r\n",
                 correct_path);
    }

    const struct route *route =
        find_route(trailing_slash ? correct_path : path);
    if (route == NULL) {
        // No route: look for a file in PUBLIC_DIR instead
        const char *file_path = strcmp(path, "/") == 0 ? "/index.html" : path;

        if (strstr(file_path, "..") != NULL) {
            printf(" -> %s\n", status_text(403));
            send_full_response(client_fd, 403, "text/plain; charset=utf-8", "",
                               "Forbidden\n", !is_head, keep);
            return keep;
        }

        int file_fd = open_public_file(file_path);
        int retry_successful = 0;
        char retry_file_path[2060];
        if (file_fd < 0) {
            // Retry for file_path with .html
            const char *dot = strchr(file_path, '.');
            if (dot == NULL) {
                snprintf(retry_file_path, sizeof retry_file_path, "%s.html",
                         file_path);
                file_fd = open_public_file(retry_file_path);
                if (file_fd >= 0) {
                    // There is a file in this path
                    retry_successful = 1;
                    file_path = retry_file_path;
                }
            }
            if (!retry_successful) {
                printf(" -> %s\n", status_text(404));
                send_full_response(client_fd, 404, "text/html; charset=utf-8",
                                   "", NOT_FOUND_PAGE, !is_head, keep);
                return keep;
            }
        }

        if (!is_get && !is_head) {
            printf("  -> %s\n", status_text(405));
            send_full_response(client_fd, 405, "text/plain; charset=utf-8",
                               "Allow: GET, HEAD\r\n", "Method not allowed\n",
                               1, keep);
            close(file_fd);
            return keep;
        }

        printf("  -> 200 OK (file %s%s)\n", PUBLIC_DIR, file_path);
        int sent = send_file(client_fd, file_fd, content_type_for(file_path),
                             is_get, keep);
        close(file_fd);
        return sent < 0 ? 0 : keep;
    }

    if (!is_get && !is_head) {
        printf("  -> 405 Method Not Allowed\n");
        send_full_response(client_fd, 405, "text/plain; charset=utf-8",
                           "Allow: GET, HEAD\r\n", "Method not allowed\n", 1,
                           keep);
        return keep;
    }

    printf("  -> %s\n", status_text(status_code));
    send_full_response(client_fd, status_code, route->content_type,
                       extra_headers, route->body, is_get, keep);

    return keep;
}

int open_listener(void) {
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    struct addrinfo *results;
    int err = getaddrinfo(NULL, PORT, &hints, &results);
    if (err != 0) {
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(err));
        return -1;
    }

    struct addrinfo *chosen = results;
    for (struct addrinfo *p = results; p != NULL; p = p->ai_next) {
        if (p->ai_family == AF_INET6) {
            chosen = p;
            break;
        }
    }

    int fd =
        socket(chosen->ai_family, chosen->ai_socktype, chosen->ai_protocol);
    if (fd < 0) {
        perror("socket");
        freeaddrinfo(results);
        return -1;
    }

    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    if (chosen->ai_family == AF_INET6) {
        int no = 0;
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &no, sizeof no);
    }

    if (bind(fd, chosen->ai_addr, chosen->ai_addrlen) < 0) {
        perror("bind");
        freeaddrinfo(results);
        close(fd);
        return -1;
    }
    freeaddrinfo(results);

    if (listen(fd, 10) < 0) {
        perror("listen");
        close(fd);
        return -1;
    }
    return fd;
}

void serve_connection(int client_fd) {
    struct timeval timeout = {0};
    timeout.tv_sec = IDLE_SECONDS;
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);

    char request[MAX_REQUEST];
    size_t total = 0;
    printf("-- [%d] connection opened\n", (int)getpid());
    while (handle_request(client_fd, request, &total)) {
    }
    printf("-- [%d] connection closed\n", (int)getpid());
    close(client_fd);
}

int main(void) {
    // flush output at every newline
    setvbuf(stdout, NULL, _IOLBF, 0);

    int server_fd = open_listener();
    if (server_fd < 0) {
        return 1;
    }
    printf("Listening on http://localhost:%s\n", PORT);

    // finished children are cleaned up automatically
    signal(SIGCHLD, SIG_IGN);

    for (;;) {

        struct sockaddr_storage client_addr;
        socklen_t addr_len = sizeof client_addr;
        int client_fd =
            accept(server_fd, (struct sockaddr *)&client_addr, &addr_len);
        if (client_fd < 0) {
            perror("accept");
            continue;
        }

        char host[NI_MAXHOST];
        char port[NI_MAXSERV];
        if (getnameinfo((struct sockaddr *)&client_addr, addr_len, host,
                        sizeof host, port, sizeof port,
                        NI_NUMERICHOST | NI_NUMERICSERV) == 0) {
            printf("-- connection from %s port %s\n", host, port);
        }

        pid_t pid = fork();

        if (pid < 0) {
            perror("fork");
            close(client_fd);
            continue;
        }

        if (pid == 0) {
            close(server_fd);
            serve_connection(client_fd);
            exit(0);
        }
        close(client_fd);
    }
}