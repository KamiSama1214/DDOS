// Moin.c
// SAFE UDP benchmark simulator.
// - By default: will only send real UDP packets to 127.0.0.1 (loopback).
// - If environment variable ALLOW_PRIVATE=1 is set, real sends to RFC1918
//   private addresses (10/8, 172.16/12, 192.168/16) are allowed.
// - Otherwise the program runs in simulation mode (no real network sends).
//
// Compile:
//   gcc -pthread -O2 -o Moin Moin.c
//
// Usage:
//   ./Moin <target_ip> <target_port> [duration_seconds] [packet_size] [threads]
//
// Examples:
//   ./Moin 127.0.0.1 9000 10 512 4
//   (To allow private-range sends, set env var) ALLOW_PRIVATE=1 ./Moin 192.168.1.10 9000 10 512 4

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <pthread.h>
#include <signal.h>
#include <errno.h>

#define DEFAULT_PACKET_SIZE 999
#define DEFAULT_THREAD_COUNT 500
#define DEFAULT_DURATION 240

volatile sig_atomic_t keep_running = 1;
unsigned long total_packets_sent = 0;
pthread_mutex_t total_lock = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
    char target_ip[64];
    int target_port;
    int duration;
    int packet_size;
    int thread_id;
    int real_send; // 1 => actually send on network, 0 => simulate
} thread_args_t;

void handle_sigint(int sig) {
    (void)sig;
    keep_running = 0;
}

// Check whether ip is loopback or RFC1918 private
int ip_is_loopback_or_private(const char *ip_str) {
    struct in_addr addr;
    if (inet_aton(ip_str, &addr) == 0) return 0;
    unsigned long a = ntohl(addr.s_addr);
    // 127.0.0.0/8
    if ((a & 0xff000000UL) == 0x7f000000UL) return 1;
    // 10.0.0.0/8
    if ((a & 0xff000000UL) == 0x0a000000UL) return 1;
    // 172.16.0.0/12 (172.16.0.0 - 172.31.255.255)
    if ((a & 0xfff00000UL) == 0xac100000UL) return 1;
    // 192.168.0.0/16
    if ((a & 0xffff0000UL) == 0xc0a80000UL) return 1;
    return 0;
}

void generate_random_payload(unsigned char *buf, int size) {
    for (int i = 0; i < size; ++i) {
        buf[i] = (unsigned char)(rand() & 0xFF);
    }
}

void *thread_main(void *arg) {
    thread_args_t *t = (thread_args_t *)arg;
    struct sockaddr_in srv;
    int sock = -1;
    unsigned char *payload = malloc(t->packet_size);
    if (!payload) {
        fprintf(stderr, "\033[1;31m[thread %d] payload alloc failed\033[0m\n", t->thread_id);
        return NULL;
    }

    generate_random_payload(payload, t->packet_size);

    if (t->real_send) {
        sock = socket(AF_INET, SOCK_DGRAM, 0);
        if (sock < 0) {
            fprintf(stderr, "\033[1;31m[thread %d] socket failed: %s\033[0m\n", t->thread_id, strerror(errno));
            free(payload);
            return NULL;
        }

        memset(&srv, 0, sizeof(srv));
        srv.sin_family = AF_INET;
        srv.sin_port = htons((uint16_t)t->target_port);
        if (inet_aton(t->target_ip, &srv.sin_addr) == 0) {
            fprintf(stderr, "\033[1;31m[thread %d] invalid target ip\033[0m\n", t->thread_id);
            close(sock);
            free(payload);
            return NULL;
        }
    }

    time_t end_time = time(NULL) + t->duration;
    unsigned long sent_by_thread = 0;

    while (keep_running && time(NULL) < end_time) {
        if (t->real_send) {
            ssize_t sent = sendto(sock, payload, t->packet_size, 0, (struct sockaddr *)&srv, sizeof(srv));
            if (sent > 0) {
                sent_by_thread++;
                pthread_mutex_lock(&total_lock);
                total_packets_sent++;
                pthread_mutex_unlock(&total_lock);
            } else {
                // on error, don't spam; short sleep
                usleep(2000);
            }
        } else {
            // Simulation mode: increment counters and sleep minimally to emulate work
            sent_by_thread++;
            pthread_mutex_lock(&total_lock);
            total_packets_sent++;
            pthread_mutex_unlock(&total_lock);
            // small pause so the program remains responsive but not busy-looping
            usleep(500); // 0.5ms
        }
    }

    if (sock >= 0) close(sock);
    free(payload);

    printf("\033[1;32mThread %d\033[0m sent \033[1;33m%lu packets\033[0m\n", t->thread_id, sent_by_thread);
    return NULL;
}

void print_header(int duration, const char *mode) {
    time_t now = time(NULL);
    struct tm tm = *localtime(&now);
    printf("\n\033[1;35m╔════════════════════════════════════════╗\033[0m\n");
    printf("\033[1;35m║ \033[1;36m★ \033[1;32mSAFE UDP BENCHMARK\033[1;36m ★ \033[1;35m║\033[0m\n");
    printf("\033[1;35m╠════════════════════════════════════════╣\033[0m\n");
    printf("\033[1;35m║ \033[1;33m✦ START TIME: \033[1;32m%04d-%02d-%02d %02d:%02d:%02d \033[1;35m║\033[0m\n",
           tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    printf("\033[1;35m║ \033[1;33m✦ DURATION:   \033[1;32m%d seconds\033[1;35m║\033[0m\n", duration);
    printf("\033[1;35m║ \033[1;33m✦ MODE:       \033[1;32m%s\033[1;35m║\033[0m\n", mode);
    printf("\033[1;35m╚════════════════════════════════════════╝\033[0m\n\n");
}

int main(int argc, char *argv[]) {
    srand((unsigned int)time(NULL) ^ (unsigned int)getpid());

    if (argc < 3) {
        fprintf(stderr, "\033[1;33mUsage: %s <target_ip> <target_port> [duration_seconds] [packet_size] [threads]\033[0m\n", argv[0]);
        return EXIT_FAILURE;
    }

    char *target_ip = argv[1];
    int target_port = atoi(argv[2]);
    int duration = (argc > 3) ? atoi(argv[3]) : DEFAULT_DURATION;
    int packet_size = (argc > 4) ? atoi(argv[4]) : DEFAULT_PACKET_SIZE;
    int thread_count = (argc > 5) ? atoi(argv[5]) : DEFAULT_THREAD_COUNT;

    if (packet_size <= 0) packet_size = DEFAULT_PACKET_SIZE;
    if (thread_count <= 0) thread_count = DEFAULT_THREAD_COUNT;
    if (duration <= 0) duration = DEFAULT_DURATION;

    // Determine whether to allow real sends beyond loopback
    const char *allow_env = getenv("ALLOW_PRIVATE");
    int allow_private = (allow_env && strcmp(allow_env, "1") == 0) ? 1 : 0;

    int is_local_or_private = ip_is_loopback_or_private(target_ip);
    int real_send = 0;
    const char *mode = "SIMULATION";

    if (is_local_or_private) {
        if (strncmp(target_ip, "127.", 4) == 0) {
            // loopback always allowed
            real_send = 1;
            mode = "LOOPBACK SEND";
        } else if (allow_private) {
            real_send = 1;
            mode = "PRIVATE RANGE SEND";
        } else {
            real_send = 0;
            mode = "SIMULATION (private sends disabled)";
        }
    } else {
        real_send = 0;
        mode = "SIMULATION (public sends disabled)";
    }

    signal(SIGINT, handle_sigint);

    print_header(duration, mode);

    pthread_t *threads = calloc(thread_count, sizeof(pthread_t));
    thread_args_t *targs = calloc(thread_count, sizeof(thread_args_t));
    if (!threads || !targs) {
        fprintf(stderr, "\033[1;31mAllocation failed\033[0m\n");
        return EXIT_FAILURE;
    }

    for (int i = 0; i < thread_count; ++i) {
        strncpy(targs[i].target_ip, target_ip, sizeof(targs[i].target_ip)-1);
        targs[i].target_ip[sizeof(targs[i].target_ip)-1] = '\0';
        targs[i].target_port = target_port;
        targs[i].duration = duration;
        targs[i].packet_size = packet_size;
        targs[i].thread_id = i;
        targs[i].real_send = real_send;

        if (pthread_create(&threads[i], NULL, thread_main, &targs[i]) != 0) {
            fprintf(stderr, "\033[1;31mFailed to create thread %d\033[0m\n", i);
            // handle partial creation gracefully
            keep_running = 0;
            break;
        }
    }

    // Main progress loop
    time_t start = time(NULL);
    while (keep_running && time(NULL) < start + duration) {
        time_t now = time(NULL);
        int elapsed = (int)difftime(now, start);
        int remaining = duration - elapsed;
        if (remaining < 0) remaining = 0;

        // single-line summary (refresh)
        printf("\r\033[1;36mTime left:\033[0m \033[1;35m%02d:%02d\033[0m  \033[1;34mTotal sent:\033[0m \033[1;35m%lu\033[0m  ",
               remaining/60, remaining%60, total_packets_sent);
        fflush(stdout);
        usleep(100000); // 100ms
    }
    printf("\n");

    // Join threads
    for (int i = 0; i < thread_count; ++i) {
        pthread_join(threads[i], NULL);
    }

    printf("\n\033[1;32mBenchmark completed.\033[0m \033[1;34mTotal packets (simulated/real):\033[0m \033[1;35m%lu\033[0m\n", total_packets_sent);

    free(threads);
    free(targs);
    return 0;
}