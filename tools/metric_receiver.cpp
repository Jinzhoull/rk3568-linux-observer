#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

namespace
{
volatile sig_atomic_t stop_requested = 0;

void handle_shutdown_signal(int)
{
    stop_requested = 1;
}

int create_listen_socket(const char* port)
{
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    addrinfo* addresses = nullptr;
    if (getaddrinfo(nullptr, port, &hints, &addresses) != 0) {
        return -1;
    }

    int listen_fd = -1;
    for (addrinfo* address = addresses; address != nullptr; address = address->ai_next) {
        const int fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (fd == -1) {
            continue;
        }

        const int enabled = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
        if (bind(fd, address->ai_addr, address->ai_addrlen) == 0 && listen(fd, 4) == 0) {
            listen_fd = fd;
            break;
        }
        close(fd);
    }

    freeaddrinfo(addresses);
    return listen_fd;
}

void receive_client(int client_fd)
{
    std::string pending;
    char buffer[1024];

    while (!stop_requested) {
        const ssize_t received = recv(client_fd, buffer, sizeof(buffer), 0);
        if (received == 0) {
            return;
        }
        if (received == -1) {
            if (errno == EINTR) {
                continue;
            }
            return;
        }

        pending.append(buffer, static_cast<std::size_t>(received));
        std::size_t line_end = 0;
        while ((line_end = pending.find('\n')) != std::string::npos) {
            std::cout << "Received: " << pending.substr(0, line_end) << std::endl;
            pending.erase(0, line_end + 1);
        }
    }
}
} // namespace

int main(int argc, char* argv[])
{
    if (argc > 2) {
        std::cerr << "Usage: " << argv[0] << " [port]" << std::endl;
        return 1;
    }

    const char* port = argc == 2 ? argv[1] : "5000";
    struct sigaction action {};
    action.sa_handler = handle_shutdown_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);

    const int listen_fd = create_listen_socket(port);
    if (listen_fd == -1) {
        std::cerr << "Unable to listen on TCP port " << port << std::endl;
        return 1;
    }

    std::cout << "Metric receiver listening on TCP port " << port << std::endl;
    while (!stop_requested) {
        const int client_fd = accept(listen_fd, nullptr, nullptr);
        if (client_fd == -1) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        receive_client(client_fd);
        close(client_fd);
    }

    close(listen_fd);
    return 0;
}
