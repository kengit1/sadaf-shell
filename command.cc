
/*
 *
 *
 * Template file.
 * You will need to add more code here to execute the command table.
 *
 * NOTE: You are responsible for fixing any bugs this code may have!
 *
 * Dev edit : added the init of _append , _err_out as they did not have an init or in clear
 * which would cause the next arg to carry that append flag !
 */

#include "command.h"
#include "tokenizer.h"
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <fcntl.h>
#include <glob.h>
#include <iostream>
#include <signal.h>
#include <sstream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>
#include <wordexp.h>

/*
 * ============================================================================
 *  MINI SHELL — IMPLEMENTATION NOTES & DEBUGGING LOG
 * ============================================================================
 *
 * This file implements a Unix-like mini shell with the following features:
 *   - Tokenization and parsing of commands, arguments, pipes, and redirections
 *   - Pipe chaining (|) with proper file-descriptor relay between children
 *   - File redirection (>, >>, <, 2>, >>&) using open() and dup2()
 *   - Built-in commands: exit, cd (including ~/HOME fallback)
 *   - Background execution (&) via fork() without waitpid()
 *   - SIGINT handling (Ctrl-C ignored by shell, children still die)
 *   - SIGCHLD handler with async-signal-safe logging to myShell_log.txt
 *   - Wildcard expansion (* and ?) via glob()
 *
 * ============================================================================
 *  BUGS FIXED DURING DEVELOPMENT (for future reference)
 * ============================================================================
 *
 * BUG 1: Precedence error in SIGCHLD handler
 *   Original:  while ((pid = waitpid(-1, &status, WNOHANG) > 0))
 *   Problem:   '>' binds tighter than '=', so pid was assigned the boolean
 *              result (0 or 1), never the actual PID. Log file showed
 *              "Child Process 1 terminated" repeatedly.
 *   Fix:       while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
 *
 * BUG 2: Double-free in parse() when input is empty
 *   Original:  delete currentSimpleCommand;  (in TOKEN_EOF block)
 *              ...
 *              else { delete currentSimpleCommand; }  (after loop)
 *   Problem:   When the line was empty, the EOF block deleted the pointer,
 *              then the post-loop else branch deleted it AGAIN.
 *              glibc aborted with "free(): double free detected in tcache 2".
 *   Fix:       Set currentSimpleCommand = nullptr after the first delete,
 *              and guard the second delete with a null check.
 *
 * BUG 3: Segfault in built_ins() on empty command
 *   Problem:   _simpleCommands[0]->_arguments[0] was dereferenced without
 *              checking if the parser had inserted an empty SimpleCommand.
 *              GDB backtrace showed the crash inside std::string's constructor.
 *   Fix:       Added guards:
 *                if (_numberOfSimpleCommands == 0) return false;
 *                if (_simpleCommands[0]->_numberOfArguments == 0) return false;
 *
 * BUG 4: Pipe input redirection applied to wrong command
 *   Problem:   '<' was applied to the LAST command in a pipeline, so
 *              `cat < in.txt | grep x` made 'cat' read from the terminal
 *              and wait for user input while 'grep' ignored the pipe.
 *   Fix:       Moved _inputFile handling to i == 0 (the first command).
 *              Output/error redirection stays on the last command.
 *
 * ============================================================================
 */

int log_fd = -1;

void sigchld_handler(int sig) {
    int saved_errno = errno;
    pid_t pid;
    int status;

    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        if (log_fd != -1) {
            char buf[256];
            int len = 0;

            // Get current time safely (no malloc)
            time_t now = time(NULL);
            struct tm tm_info;
            localtime_r(&now, &tm_info);

            // manually into buf
            //
            buf[len++] = '[';
            // Year (4 digits)
            int year = tm_info.tm_year + 1900;
            buf[len++] = '0' + (year / 1000) % 10;
            buf[len++] = '0' + (year / 100) % 10;
            buf[len++] = '0' + (year / 10) % 10;
            buf[len++] = '0' + year % 10;
            buf[len++] = '-';
            // Month (2 digits)
            buf[len++] = '0' + (tm_info.tm_mon + 1) / 10;
            buf[len++] = '0' + (tm_info.tm_mon + 1) % 10;
            buf[len++] = '-';
            // Day (2 digits)
            buf[len++] = '0' + tm_info.tm_mday / 10;
            buf[len++] = '0' + tm_info.tm_mday % 10;
            buf[len++] = ' ';
            // Hour
            buf[len++] = '0' + tm_info.tm_hour / 10;
            buf[len++] = '0' + tm_info.tm_hour % 10;
            buf[len++] = ':';
            // Minute
            buf[len++] = '0' + tm_info.tm_min / 10;
            buf[len++] = '0' + tm_info.tm_min % 10;
            buf[len++] = ':';
            // Second
            buf[len++] = '0' + tm_info.tm_sec / 10;
            buf[len++] = '0' + tm_info.tm_sec % 10;
            buf[len++] = ']';
            buf[len++] = ' ';

            // Write "Child Process " (13 chars)
            const char *prefix = "Child Process ";
            for (int i = 0; prefix[i] != '\0'; i++)
                buf[len++] = prefix[i];

            // Manual integer to string conversion for PID
            char pid_str[16];
            int p_len = 0;
            if (pid == 0) {
                pid_str[p_len++] = '0';
            } else {
                pid_t temp = pid;
                while (temp > 0) {
                    pid_str[p_len++] = '0' + (temp % 10);
                    temp /= 10;
                }
            }
            for (int i = p_len - 1; i >= 0; i--) {
                buf[len++] = pid_str[i];
            }

            // Write " terminated.\n"
            const char *suffix = " terminated.\n";
            for (int i = 0; suffix[i] != '\0'; i++)
                buf[len++] = suffix[i];

            write(log_fd, buf, len);
        }
    }
    errno = saved_errno;
}

void parse(std::vector<Token> &tokens) {
    Command currentCommand;
    SimpleCommand *currentSimpleCommand = new SimpleCommand();
    // the parsing step
    for (size_t i = 0; i < tokens.size(); i++) {
        Token &token = tokens[i];

        if (token.type == TOKEN_COMMAND || token.type == TOKEN_ARGUMENT) {
            // strdup gives a char * while duplicating the given string !!
            // the globbing edit
            std::string val = token.value;

            // Check if it has wildcard characters
            if (val.find('*') != std::string::npos || val.find('?') != std::string::npos) {
                glob_t globbuf;
                globbuf.gl_offs = 0;

                // GLOB_NOCHECK: if no match, return the pattern itself
                int ret = glob(val.c_str(), GLOB_NOCHECK, NULL, &globbuf);

                if (ret == 0) {
                    for (size_t k = 0; k < globbuf.gl_pathc; k++) {
                        currentSimpleCommand->insertArgument(strdup(globbuf.gl_pathv[k]));
                    }
                } else {
                    // Fallback: insert the original string
                    currentSimpleCommand->insertArgument(strdup(val.c_str()));
                }
                globfree(&globbuf);
            } else {
                currentSimpleCommand->insertArgument(strdup(token.value.c_str()));
            }
        } else if (token.type == TOKEN_PIPE) {
            // the first simple command have ended , register it into the 2d array of the Command
            currentCommand.insertSimpleCommand(currentSimpleCommand);
            currentSimpleCommand = new SimpleCommand();
        } else if (token.type == TOKEN_REDIRECT) {
            // get the name of the new direction
            currentCommand._outFile = strdup(tokens[i + 1].value.c_str());
            // skip that so it does not get processed as an arg
            i++;
        } else if (token.type == TOKEN_APPEND) {
            // to differntiate the redirection from append , we use that flag
            currentCommand._append = 1;
            currentCommand._outFile = strdup(tokens[i + 1].value.c_str());
            i++;
        } else if (token.type == TOKEN_INPUT) {
            currentCommand._inputFile = strdup(tokens[i + 1].value.c_str());
            i++;
        } else if (token.type == TOKEN_ERROR) {
            currentCommand._errFile = strdup(tokens[i + 1].value.c_str());
            i++;
        } else if (token.type == TOKEN_REDIRECT_AND_ERROR) {
            // to seperate the error as this will write the error into the file not the terminal
            // currentCommand._append = 1;
            currentCommand._out_error = 1;
            currentCommand._outFile = strdup(tokens[i + 1].value.c_str());
            currentCommand._errFile = strdup(tokens[i + 1].value.c_str());
            i++;
        } else if (token.type == TOKEN_BACKGROUND) {
            currentCommand._background = 1;
        } else if (token.type == TOKEN_EOF) {
            if (currentSimpleCommand->_numberOfArguments > 0) {
                currentCommand.insertSimpleCommand(currentSimpleCommand);
            } else {
                delete currentSimpleCommand;
                currentSimpleCommand = nullptr;
            }
            break;
        }
    }
    if (currentCommand._numberOfSimpleCommands > 0) {
        currentCommand.execute();
    } else {
        if (currentSimpleCommand != nullptr) {
            delete currentSimpleCommand;
        }
    }
}

SimpleCommand::SimpleCommand() {
    _numberOfAvailableArguments = 5;
    _numberOfArguments = 0;
    _arguments = (char **)malloc(_numberOfAvailableArguments * sizeof(char *));
}

void SimpleCommand::insertArgument(char *argument) {
    if (_numberOfAvailableArguments == _numberOfArguments + 1) {
        _numberOfAvailableArguments *= 2;
        _arguments = (char **)realloc(_arguments, _numberOfAvailableArguments * sizeof(char *));
    }

    _arguments[_numberOfArguments] = argument;
    _arguments[_numberOfArguments + 1] = NULL;

    _numberOfArguments++;
}

Command::Command() {
    _numberOfAvailableSimpleCommands = 1;
    _numberOfSimpleCommands = 0;
    // IT was set to 0 AFTER the mallco which it have been set by a random number of bytes
    _simpleCommands = (SimpleCommand **)malloc(_numberOfSimpleCommands * sizeof(SimpleCommand *));

    _outFile = 0;
    _inputFile = 0;
    _errFile = 0;
    _out_error = 0;
    _background = 0;
    _append = 0; // must be set so we can use it for classification and also to be reset correctly
}

void Command::insertSimpleCommand(SimpleCommand *simpleCommand) {
    if (_numberOfAvailableSimpleCommands == _numberOfSimpleCommands) {
        _numberOfAvailableSimpleCommands *= 2;
        _simpleCommands = (SimpleCommand **)realloc(
            _simpleCommands, _numberOfAvailableSimpleCommands * sizeof(SimpleCommand *));
    }

    _simpleCommands[_numberOfSimpleCommands] = simpleCommand;
    _numberOfSimpleCommands++;
}

void Command::clear() {
    for (int i = 0; i < _numberOfSimpleCommands; i++) {
        for (int j = 0; j < _simpleCommands[i]->_numberOfArguments; j++) {
            free(_simpleCommands[i]->_arguments[j]);
        }

        free(_simpleCommands[i]->_arguments);
        free(_simpleCommands[i]);
    }

    if (_outFile) {
        free(_outFile);
    }

    if (_inputFile) {
        free(_inputFile);
    }

    if (_errFile) {
        free(_errFile);
    }

    _numberOfSimpleCommands = 0;
    _outFile = 0;
    _inputFile = 0;
    _errFile = 0;
    _out_error = 0;
    _background = 0;
    _append = 0;
}

void Command::print() {
    printf("\n\n");
    printf("              COMMAND TABLE                \n");
    printf("\n");
    printf("  #   Simple Commands\n");
    printf("  --- ----------------------------------------------------------\n");

    for (int i = 0; i < _numberOfSimpleCommands; i++) {
        printf("  %-3d ", i);
        for (int j = 0; j < _simpleCommands[i]->_numberOfArguments; j++) {
            printf("\"%s\" \t", _simpleCommands[i]->_arguments[j]);
        }
    }

    printf("\n\n");
    printf("  Output       Input        Error        Err&Out       Background\n");
    printf("  ------------ ------------ ------------ ------------ ------------\n");
    printf("  %-12s %-12s %-12s %-12s %-12s\n", _outFile ? _outFile : "default",
           _inputFile ? _inputFile : "default", _errFile ? _errFile : "default",
           _out_error == 1 ? _errFile : "default", _background ? "YES" : "NO");
    printf("\n\n");
}

void Command::execute() {
    // if pressed enter immedietly
    if (_numberOfSimpleCommands == 0) {
        clear();
        return;
    }
    // no longer need for the test print
    // print();
    // create builtins that mutate the state of the shell itself
    if (built_ins()) {
        clear();
        return;
    }

    // handling the pipes
    // create an array of pid for each simpleCommand
    pid_t *pids =
        new pid_t[_numberOfSimpleCommands]; // the counter where we track the prev simpleCommand
    int prev_pipe_read = 0;

    // the big loop which all the magic happens in
    for (int i = 0; i < _numberOfSimpleCommands; i++) {
        int pipefd[2] = {-1, -1};

        if (i < _numberOfSimpleCommands - 1) {
            if (pipe(pipefd) == -1) {
                perror("pipe");
                exit(1);
            }
        }

        pid_t pid = fork();
        pids[i] = pid;

        if (pid == -1) {
            perror("fork");
        } else if (pid == 0) {
            // child process complete
            // handle redirections along with pipes
            // input from prev
            if (prev_pipe_read != 0) {
                // handle it from the previopus session
                dup2(prev_pipe_read, 0);
                close(prev_pipe_read);
            }
            // output to next pipe
            if (i < _numberOfSimpleCommands - 1) {
                close(pipefd[0]);
                dup2(pipefd[1], 1);
                close(pipefd[1]);
            }

            // handle input redirection for the first command only
            if (i == 0 && _inputFile) {
                int fd_in = open(_inputFile, O_RDONLY);
                if (fd_in < 0) {
                    perror("open input");
                    exit(1);
                }
                dup2(fd_in, 0);
                close(fd_in);
            }

            // redirection only in last command
            if (i == _numberOfSimpleCommands - 1) {

                // handle output redirection
                if (_outFile) {
                    int flags = O_WRONLY | O_CREAT; // macro falgs from the file control
                    if (_append) {
                        flags |= O_APPEND; // >>
                    } else {
                        flags |= O_TRUNC; // >
                    }
                    int fd_out = open(_outFile, flags, 0666);
                    if (fd_out < 0) {
                        perror("open output");
                        exit(1);
                    }
                    dup2(fd_out, 1);
                    close(fd_out);
                }
                // handle error
                if (_errFile) {
                    int fd_err = open(_errFile, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                    if (fd_err < 0) {
                        perror("open error");
                        exit(1);
                    }
                    // If _out_error is set, we want stderr to go to the same file as stdout
                    if (_out_error) {
                        dup2(1, 2);
                    } else {
                        dup2(fd_err, 2);
                    }
                    close(fd_err);
                }
            }
            // execution
            execvp(_simpleCommands[i]->_arguments[0], _simpleCommands[i]->_arguments);
            // only returns if it fails. if it succeeds, your process is completely replaced by
            // child and the code after it is never reached. Meanwhile, the parent is sitting in
            // waitpid(pid, NULL, 0). When the child dies, waitpid returns. Then the parent calls
            // clear(), prompt(), and asks for your next command. The child is gone; the parent
            // survives. That is the magic of fork().
            perror("execvp");
            exit(1);
        } else {
            // parent side
            if (prev_pipe_read != 0) {
                close(prev_pipe_read);
            }
            if (i < _numberOfSimpleCommands - 1) {
                close(pipefd[1]);
                prev_pipe_read = pipefd[0];
            }
        }
        // creating child processes
    }
    if (_background == 0) {
        for (int i = 0; i < _numberOfSimpleCommands; i++) {
            while (waitpid(pids[i], NULL, 0) == -1) {
                if (errno != EINTR)
                    break;
            }
        }
    }
    delete[] pids;
    clear();
    // prompt();
}
bool Command::built_ins() {
    // Safety check: if no arguments, it's not a built-in
    if (_numberOfSimpleCommands == 0)
        return false;
    if (_simpleCommands[0]->_numberOfArguments == 0)
        return false;

    std::string cmdCommand = _simpleCommands[0]->_arguments[0];
    if (cmdCommand == "exit") {
        printf("You have exited myShell, goodbye!! \n");
        exit(0);
    }
    if (cmdCommand == "cd") {
        char *dir = _simpleCommands[0]->_arguments[1];
        if (dir == NULL)
            dir = getenv("HOME");
        if (dir == NULL) {
            fprintf(stderr, "cd : HOME not set\n");
        } else if (chdir(dir) != 0) {
            perror("cd");
        }
        return true;
    }
    return false;
}
void Command::prompt() {
    std::string input;
    while (true) {
        // every time we end a line , we paste the shell starters
        printf("myshell> ");
        fflush(stdout);
        if (!std::getline(std::cin, input)) {
            // handle ctrl-d to exit gracefully
            printf("\n");
            break;
        }
        std::vector<Token> tokens = tokenize(input);
        parse(tokens);
    }
}

Command Command::_currentCommand;
SimpleCommand *Command::_currentSimpleCommand;

int main() {
    // open the log
    log_fd = open("myShell_log.txt", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (log_fd == -1) {
        perror("open log file");
    }
    // ignore teh ctrl c
    signal(SIGINT, SIG_IGN);
    // get the handler
    signal(SIGCHLD, sigchld_handler);

    Command::_currentCommand.prompt();

    if (log_fd != -1)
        close(log_fd);
    return 0;
}
