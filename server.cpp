#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>

static const int DEFAULT_PORT = 12345;

// Флаги, через которые обработчики сигналов сообщают основному циклу о событии
volatile sig_atomic_t was_sighup = 0;
volatile sig_atomic_t was_stop = 0;

// Обработчики только фиксируют событие
static void sighup_handler(int)
{
    was_sighup = 1;
}

static void stop_handler(int)
{
    was_stop = 1;
}

int main(int argc, char* argv[])
{
    int port = DEFAULT_PORT;
    if (argc > 1) {
        char* end = nullptr;
        errno = 0;
        long value = std::strtol(argv[1], &end, 10);
        if (errno != 0 || end == argv[1] || *end != '\0' || value < 1 || value > 65535) {
            std::cerr << "invalid port: " << argv[1] << " (expected 1..65535)" << std::endl;
            return EXIT_FAILURE;
        }
        port = static_cast<int>(value);
    }

    // Блокировка сигналов в основном потоке выполняется ДО установки обработчиков:
    // иначе сигнал, пришедший между sigaction() и sigprocmask(), поднял бы флаг
    // вне pselect() и был бы замечен только при следующем событии.
    // Вне pselect() сигналы не прерывают программу, а откладываются ядром.
    sigset_t blocked_mask;
    sigset_t original_mask;
    sigemptyset(&blocked_mask);
    sigaddset(&blocked_mask, SIGHUP);
    sigaddset(&blocked_mask, SIGINT);
    sigaddset(&blocked_mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &blocked_mask, &original_mask) == -1) {
        perror("sigprocmask");
        return EXIT_FAILURE;
    }

    // маска на время ожидания: исходная, но с гарантированно разблокированными сигналами
    sigset_t wait_mask = original_mask;
    sigdelset(&wait_mask, SIGHUP);
    sigdelset(&wait_mask, SIGINT);
    sigdelset(&wait_mask, SIGTERM);

    // 1. Создание TCP-сокета; неблокирующий режим, чтобы accept() не мог зависнуть,
    //    если клиент разорвал соединение между pselect() и accept()
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd == -1) {
        perror("socket");
        return EXIT_FAILURE;
    }
    int flags = fcntl(server_fd, F_GETFL, 0);
    if (flags == -1 || fcntl(server_fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        perror("fcntl");
        close(server_fd);
        return EXIT_FAILURE;
    }

    // 2. Разрешение повторного использования локального адреса
    int reuse = 1;
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == -1) {
        perror("setsockopt");
        close(server_fd);
        return EXIT_FAILURE;
    }

    // 3. Привязка к адресу и порту, 4. прослушивание
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);
    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) == -1) {
        perror("bind");
        close(server_fd);
        return EXIT_FAILURE;
    }
    if (listen(server_fd, 16) == -1) {
        perror("listen");
        close(server_fd);
        return EXIT_FAILURE;
    }

    // 5. Установка обработчиков сигналов (сигналы уже заблокированы выше):
    //    SIGHUP — сигнал из задания, SIGINT/SIGTERM — для корректного завершения
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = sighup_handler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0;
    if (sigaction(SIGHUP, &action, NULL) == -1) {
        perror("sigaction");
        close(server_fd);
        return EXIT_FAILURE;
    }
    action.sa_handler = stop_handler;
    if (sigaction(SIGINT, &action, NULL) == -1 || sigaction(SIGTERM, &action, NULL) == -1) {
        perror("sigaction");
        close(server_fd);
        return EXIT_FAILURE;
    }

    std::cout << "listening on port " << port << ", pid " << getpid() << std::endl;

    int client_fd = -1;
    char buffer[4096];

    // 7. Основной цикл
    while (!was_stop) {
        // набор дескрипторов формируется заново перед каждым вызовом pselect()
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(server_fd, &read_fds);
        int max_fd = server_fd;
        if (client_fd != -1) {
            FD_SET(client_fd, &read_fds);
            if (client_fd > max_fd)
                max_fd = client_fd;
        }

        // атомарно: установить wait_mask и уснуть; после возврата маска восстанавливается
        int ready = pselect(max_fd + 1, &read_fds, NULL, NULL, NULL, &wait_mask);
        int saved_errno = errno; // вывод на экран ниже может изменить errno

        // обработка сигнала
        if (was_sighup) {
            was_sighup = 0;
            std::cout << "received SIGHUP" << std::endl;
        }

        if (ready == -1) {
            if (saved_errno == EINTR)
                continue; // прерывание сигналом: наборы дескрипторов не определены
            errno = saved_errno;
            perror("pselect");
            break;
        }

        // новое подключение
        if (FD_ISSET(server_fd, &read_fds)) {
            int new_fd = accept(server_fd, NULL, NULL);
            if (new_fd == -1) {
                // клиент успел разорвать соединение: это не ошибка сервера
                if (errno != EAGAIN && errno != EWOULDBLOCK && errno != ECONNABORTED)
                    perror("accept");
            } else {
                std::cout << "new connection" << std::endl;
                if (client_fd == -1) {
                    client_fd = new_fd;
                    std::cout << "connection accepted" << std::endl;
                } else {
                    close(new_fd);
                    std::cout << "connection closed: another client is already connected" << std::endl;
                }
            }
        }

        // данные от клиента
        if (client_fd != -1 && FD_ISSET(client_fd, &read_fds)) {
            ssize_t received = recv(client_fd, buffer, sizeof(buffer), 0);
            if (received > 0) {
                std::cout << "received " << received << " bytes" << std::endl;
            } else if (received == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                // данных пока нет (возможно, если сокет унаследовал O_NONBLOCK): ждём дальше
            } else {
                if (received == 0)
                    std::cout << "client disconnected" << std::endl;
                else
                    perror("recv");
                close(client_fd);
                client_fd = -1;
            }
        }
    }

    // 8. Корректное завершение: освобождение ресурсов в обратном порядке
    std::cout << "shutting down" << std::endl;
    if (client_fd != -1)
        close(client_fd);
    close(server_fd);
    sigprocmask(SIG_SETMASK, &original_mask, NULL);
    return EXIT_SUCCESS;
}
