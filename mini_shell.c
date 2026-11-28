#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_LINE    1024
#define MAX_ARGS    64
#define PROMPT      "myshell> "

static void setup_shell_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_IGN;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("sigaction SIGINT");
    }
}

static void restore_child_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("sigaction SIGINT (child)");
    }
    if (sigaction(SIGQUIT, &sa, NULL) == -1) {
        perror("sigaction SIGQUIT (child)");
    }
}

static void trim_newline(char *line)
{
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
        line[--len] = '\0';
    }
}

static int tokenize(char *line, char *argv[], int max_args)
{
    int count = 0;
    char *saveptr = NULL;
    char *tok = strtok_r(line, " \t", &saveptr);

    while (tok != NULL) {
        if (count >= max_args - 1) {
            fprintf(stderr, "myshell: too many arguments\n");
            return -1;
        }
        argv[count++] = tok;
        tok = strtok_r(NULL, " \t", &saveptr);
    }
    argv[count] = NULL;
    return count;
}

static int is_builtin(const char *name)
{
    return strcmp(name, "cd") == 0 ||
           strcmp(name, "exit") == 0;
}

static int run_builtin(char *argv[], int argc)
{
    if (strcmp(argv[0], "exit") == 0) {
        return 1;
    }

    if (strcmp(argv[0], "cd") == 0) {
        const char *target;
        if (argc > 2) {
            fprintf(stderr, "cd: too many arguments\n");
            return 0;
        }
        if (argc == 2) {
            target = argv[1];
        } else {
            target = getenv("HOME");
            if (target == NULL) {
                fprintf(stderr, "cd: HOME not set\n");
                return 0;
            }
        }
        if (chdir(target) == -1) {
            perror("cd");
        }
        return 0;
    }

    return 0;
}

static int apply_redirection(const char *dest)
{
    int fd = open(dest, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd == -1) {
        perror("open");
        return -1;
    }
    if (dup2(fd, STDOUT_FILENO) == -1) {
        perror("dup2");
        close(fd);
        return -1;
    }
    if (close(fd) == -1) {
        perror("close");
        return -1;
    }
    return 0;
}

static void run_simple_command(char *argv[], const char *redirect_dest)
{
    pid_t pid = fork();
    if (pid == -1) {
        perror("fork");
        return;
    }

    if (pid == 0) {
        restore_child_signals();

        if (redirect_dest != NULL) {
            if (apply_redirection(redirect_dest) == -1) {
                _exit(EXIT_FAILURE);
            }
        }

        execvp(argv[0], argv);
        perror("execvp");
        _exit(EXIT_FAILURE);
    }

    int status;
    if (waitpid(pid, &status, 0) == -1) {
        perror("waitpid");
    }
}

static void run_pipeline(char *left_argv[], char *right_argv[],
                         const char *redirect_dest)
{
    int pipefd[2];
    if (pipe(pipefd) == -1) {
        perror("pipe");
        return;
    }

    pid_t c1 = fork();
    if (c1 == -1) {
        perror("fork");
        close(pipefd[0]);
        close(pipefd[1]);
        return;
    }

    if (c1 == 0) {
        restore_child_signals();

        if (dup2(pipefd[1], STDOUT_FILENO) == -1) {
            perror("dup2");
            _exit(EXIT_FAILURE);
        }
        if (close(pipefd[0]) == -1) { perror("close"); _exit(EXIT_FAILURE); }
        if (close(pipefd[1]) == -1) { perror("close"); _exit(EXIT_FAILURE); }

        execvp(left_argv[0], left_argv);
        perror("execvp (left)");
        _exit(EXIT_FAILURE);
    }

    pid_t c2 = fork();
    if (c2 == -1) {
        perror("fork");
        close(pipefd[0]);
        close(pipefd[1]);
        if (waitpid(c1, NULL, 0) == -1) perror("waitpid");
        return;
    }

    if (c2 == 0) {
        restore_child_signals();

        if (dup2(pipefd[0], STDIN_FILENO) == -1) {
            perror("dup2");
            _exit(EXIT_FAILURE);
        }
        if (close(pipefd[0]) == -1) { perror("close"); _exit(EXIT_FAILURE); }
        if (close(pipefd[1]) == -1) { perror("close"); _exit(EXIT_FAILURE); }

        if (redirect_dest != NULL) {
            if (apply_redirection(redirect_dest) == -1) {
                _exit(EXIT_FAILURE);
            }
        }

        execvp(right_argv[0], right_argv);
        perror("execvp (right)");
        _exit(EXIT_FAILURE);
    }

    if (close(pipefd[0]) == -1) perror("close");
    if (close(pipefd[1]) == -1) perror("close");

    int status;
    if (waitpid(c1, &status, 0) == -1) perror("waitpid c1");
    if (waitpid(c2, &status, 0) == -1) perror("waitpid c2");
}

static int process_line(char *line)
{
    trim_newline(line);

    if (line[0] == '\0') {
        return 0;
    }

    char line_copy[MAX_LINE];
    strncpy(line_copy, line, sizeof(line_copy) - 1);
    line_copy[sizeof(line_copy) - 1] = '\0';

    char *tokens[MAX_ARGS];
    int ntokens = tokenize(line_copy, tokens, MAX_ARGS);
    if (ntokens < 0) {
        return 0;
    }
    if (ntokens == 0) {
        return 0;
    }

    int redirect_pos = -1;
    for (int i = 0; i < ntokens; i++) {
        if (strcmp(tokens[i], ">") == 0) {
            redirect_pos = i;
            break;
        }
    }

    const char *redirect_dest = NULL;

    if (redirect_pos != -1) {
        if (redirect_pos == ntokens - 1) {
            fprintf(stderr, "myshell: syntax error: missing file after '>'\n");
            return 0;
        }
        if (redirect_pos + 2 != ntokens) {
            fprintf(stderr, "myshell: syntax error: extra tokens after '>'\n");
            return 0;
        }
        redirect_dest = tokens[redirect_pos + 1];
        tokens[redirect_pos] = NULL;
        ntokens = redirect_pos;
        if (ntokens == 0) {
            fprintf(stderr, "myshell: syntax error: no command before '>'\n");
            return 0;
        }
    }

    int pipe_pos = -1;
    for (int i = 0; i < ntokens; i++) {
        if (strcmp(tokens[i], "|") == 0) {
            pipe_pos = i;
            break;
        }
    }

    if (pipe_pos == -1) {
        if (is_builtin(tokens[0])) {
            if (redirect_dest != NULL) {
                fprintf(stderr, "myshell: redirection not supported for built-in '%s'\n",
                        tokens[0]);
                return 0;
            }
            return run_builtin(tokens, ntokens);
        }
        run_simple_command(tokens, redirect_dest);
        return 0;
    }

    if (pipe_pos == 0 || pipe_pos == ntokens - 1) {
        fprintf(stderr, "myshell: syntax error near '|'\n");
        return 0;
    }

    for (int i = pipe_pos + 1; i < ntokens; i++) {
        if (strcmp(tokens[i], "|") == 0) {
            fprintf(stderr, "myshell: only one pipe is supported\n");
            return 0;
        }
    }

    char *left_argv[MAX_ARGS];
    char *right_argv[MAX_ARGS];

    int li = 0;
    for (int i = 0; i < pipe_pos; i++) {
        left_argv[li++] = tokens[i];
    }
    left_argv[li] = NULL;

    int ri = 0;
    for (int i = pipe_pos + 1; i < ntokens; i++) {
        right_argv[ri++] = tokens[i];
    }
    right_argv[ri] = NULL;

    if (li == 0 || ri == 0) {
        fprintf(stderr, "myshell: syntax error near '|'\n");
        return 0;
    }

    if (is_builtin(left_argv[0]) || is_builtin(right_argv[0])) {
        fprintf(stderr, "myshell: built-in in pipeline is not supported\n");
        return 0;
    }

    run_pipeline(left_argv, right_argv, redirect_dest);
    return 0;
}

int main(void)
{
    char line[MAX_LINE];

    setup_shell_signals();

    for (;;) {
        printf(PROMPT);
        fflush(stdout);

        if (fgets(line, sizeof(line), stdin) == NULL) {
            if (feof(stdin)) {
                printf("\n");
                break;
            }
            perror("fgets");
            break;
        }

        if (process_line(line)) {
            break;
        }
    }

    return EXIT_SUCCESS;
}
