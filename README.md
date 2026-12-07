A minimal HTTP/1.1 server written in C using raw POSIX sockets. No frameworks, no third-party libraries, just the standard C library and the Linux socket API.

I built it to understand what web frameworks do under the hood: how a request travels from a TCP connection to a parsed HTTP message, and how a response gets back.

I used the [/teach](https://www.aihero.dev/skills-teach) skill with Claude Code to help me with explaining everything and 

## Acknowledgements
I used the [/teach](https://www.aihero.dev/skills-teach) skill with Claude Code to help me understand sockets, HTTP and C memory handling while building this project. I wrote the code myself and used the AI to explain concepts and review my work.

## Requirements

- Linux (developed on Ubuntu under WSL2)
- `gcc` (`sudo apt install build-essential`)
- `curl` and `nc` (netcat) for testing

## Build and run

```bash
gcc -Wall -Wextra -g server.c -o server
./server
```

## Resources

- `man 2 socket`, `man 2 bind`, `man 2 recv`
- [RFC 9112: HTTP/1.1](https://www.rfc-editor.org/rfc/rfc9112)
- [Beej's Guide to Network Programming](https://beej.us/guide/bgnet/)
