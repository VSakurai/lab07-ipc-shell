#define _POSIX_C_SOURCE 200809L

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t got_sigterm = 0;

static void on_sigterm(int signo)
{
    (void)signo;
    got_sigterm = 1;
}

int main(int argc, char **argv)
{
    int use_default = 0;

    if (argc > 1 && strcmp(argv[1], "default") == 0) {
        use_default = 1;
    }

    pid_t pid = fork();
    if (pid == -1) {
        perror("fork");
        return EXIT_FAILURE;
    }

    if (pid == 0) {
        if (!use_default) {
            struct sigaction sa;
            memset(&sa, 0, sizeof(sa));
            sa.sa_handler = on_sigterm;
            sigemptyset(&sa.sa_mask);
            sa.sa_flags = 0;
            if (sigaction(SIGTERM, &sa, NULL) == -1) {
                perror("sigaction");
                _exit(EXIT_FAILURE);
            }
        }

        while (!got_sigterm) {
            pause();
        }

        const char msg[] = "Child: SIGTERM received, cleaning up\n";
        if (write(STDOUT_FILENO, msg, sizeof(msg) - 1) == -1) {
        }

        const char msg2[] = "Child: exiting gracefully\n";
        if (write(STDOUT_FILENO, msg2, sizeof(msg2) - 1) == -1) {
        }

        _exit(EXIT_SUCCESS);
    }

    sleep(2);

    printf("Parent: sending SIGTERM to child %d\n", (int)pid);
    fflush(stdout);

    if (kill(pid, SIGTERM) == -1) {
        perror("kill");
        return EXIT_FAILURE;
    }

    int status;
    if (waitpid(pid, &status, 0) == -1) {
        perror("waitpid");
        return EXIT_FAILURE;
    }

    if (WIFSIGNALED(status)) {
        printf("Parent: child killed by signal %d\n", WTERMSIG(status));
    } else if (WIFEXITED(status)) {
        printf("Parent: child exited with status %d\n", WEXITSTATUS(status));
    }

    return EXIT_SUCCESS;
}
