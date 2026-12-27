/* Disassemble one sized ELF function and optionally annotate its instructions.
 * The default report, symbol lookup and LLVM table views are native C. The
 * optional --uops mode needs XED-to-XML's Python binding for decoding and
 * matching, so it runs that one external helper through python3.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

enum
{
    FUNCTION_INSTRUCTION_BYTES = 32
};

typedef struct FunctionText FunctionText;
struct FunctionText
{
    char *bytes;
    size_t length;
    size_t capacity;
};

typedef struct FunctionRun FunctionRun;
struct FunctionRun
{
    FunctionText output;
    FunctionText error;
    int status;
    int spawn_errno;
    int exec_errno;
};

typedef struct FunctionInstruction FunctionInstruction;
struct FunctionInstruction
{
    uint64_t address;
    unsigned char bytes[FUNCTION_INSTRUCTION_BYTES];
    size_t size;
};

typedef struct FunctionArguments FunctionArguments;
struct FunctionArguments
{
    const char *binary;
    const char *symbol;
    const char *uops;
    const char **mca;
    size_t mca_count;
    size_t mca_capacity;
};

typedef enum FunctionParseResult FunctionParseResult;
enum FunctionParseResult
{
    FUNCTION_PARSE_OK,
    FUNCTION_PARSE_HELP,
    FUNCTION_PARSE_ERROR
};

static void function_text_free(FunctionText *text)
{
    free(text->bytes);
    text->bytes = NULL;
    text->length = 0;
    text->capacity = 0;
}

static void function_text_clear(FunctionText *text)
{
    text->length = 0;
    if (text->bytes != NULL)
    {
        text->bytes[0] = '\0';
    }
}

static bool function_text_reserve(FunctionText *text, size_t extra)
{
    bool result = false;
    if (extra <= SIZE_MAX - text->length && text->length <= SIZE_MAX - extra - 1)
    {
        size_t required = text->length + extra + 1;
        if (required > text->capacity)
        {
            size_t capacity = text->capacity == 0 ? 256 : text->capacity;
            while (capacity < required && capacity <= SIZE_MAX / 2)
            {
                capacity *= 2;
            }
            if (capacity < required)
            {
                capacity = required;
            }
            char *bytes = realloc(text->bytes, capacity);
            if (bytes != NULL)
            {
                text->bytes = bytes;
                text->capacity = capacity;
            }
        }
        if (text->capacity >= required)
        {
            text->bytes[text->length] = '\0';
            result = true;
        }
    }
    return result;
}

static bool function_text_append(FunctionText *text, const void *bytes, size_t size)
{
    bool result = function_text_reserve(text, size);
    if (result)
    {
        if (size != 0)
        {
            memcpy(text->bytes + text->length, bytes, size);
        }
        text->length += size;
        text->bytes[text->length] = '\0';
    }
    return result;
}

static bool function_text_append_char(FunctionText *text, char value)
{
    bool result = function_text_append(text, &value, 1);
    return result;
}

static bool function_text_set(FunctionText *text, const char *bytes, size_t size)
{
    function_text_clear(text);
    bool result = function_text_append(text, bytes, size);
    return result;
}

static bool function_text_append_format(FunctionText *text, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    va_list copy;
    va_copy(copy, arguments);
    int count = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    bool result = count >= 0 && function_text_reserve(text, (size_t)count);
    if (result)
    {
        vsnprintf(text->bytes + text->length, (size_t)count + 1, format, arguments);
        text->length += (size_t)count;
    }
    va_end(arguments);
    return result;
}

static bool function_set_error(FunctionText *error, const char *format, ...)
{
    function_text_clear(error);
    va_list arguments;
    va_start(arguments, format);
    va_list copy;
    va_copy(copy, arguments);
    int count = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    bool result = count >= 0 && function_text_reserve(error, (size_t)count);
    if (result)
    {
        vsnprintf(error->bytes + error->length, (size_t)count + 1, format, arguments);
        error->length += (size_t)count;
    }
    va_end(arguments);
    return result;
}

static bool function_text_contains(const FunctionText *text, const char *needle)
{
    size_t needle_length = strlen(needle);
    bool result = false;
    if (needle_length <= text->length)
    {
        size_t limit = text->length - needle_length;
        for (size_t i = 0; i <= limit && !result; ++i)
        {
            result = memcmp(text->bytes + i, needle, needle_length) == 0;
        }
    }
    return result;
}

static bool function_text_has_non_space(const FunctionText *text)
{
    bool result = false;
    for (size_t i = 0; i < text->length && !result; ++i)
    {
        result = !isspace((unsigned char)text->bytes[i]);
    }
    return result;
}

static bool function_next_line(const FunctionText *text, size_t *offset, const char **line, size_t *length)
{
    bool result = *offset < text->length;
    if (result)
    {
        size_t start = *offset;
        size_t end = start;
        while (end < text->length && text->bytes[end] != '\n')
        {
            ++end;
        }
        *offset = end < text->length ? end + 1 : end;
        if (end > start && text->bytes[end - 1] == '\r')
        {
            --end;
        }
        *line = text->bytes + start;
        *length = end - start;
    }
    return result;
}

static bool function_is_lower_hex(char value)
{
    bool result = (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
    return result;
}

static unsigned int function_hex_value(char value)
{
    unsigned int result = value <= '9' ? (unsigned int)(value - '0') : (unsigned int)(value - 'a' + 10);
    return result;
}

static bool function_is_word(char value)
{
    bool result = isalnum((unsigned char)value) || value == '_';
    return result;
}

static bool function_parse_hex_digits(const char *bytes, size_t start, size_t end, uint64_t *value)
{
    bool result = end > start;
    uint64_t parsed = 0;
    for (size_t i = start; i < end && result; ++i)
    {
        unsigned int digit = function_hex_value(bytes[i]);
        result = parsed <= (UINT64_MAX - digit) / 16;
        if (result)
        {
            parsed = parsed * 16 + digit;
        }
    }
    if (result)
    {
        *value = parsed;
    }
    return result;
}

static void function_close_descriptor(int *descriptor)
{
    if (*descriptor >= 0)
    {
        close(*descriptor);
        *descriptor = -1;
    }
}

static bool function_set_nonblocking(int descriptor)
{
    bool result = true;
    if (descriptor >= 0)
    {
        int flags = fcntl(descriptor, F_GETFL);
        result = flags >= 0 && fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) == 0;
    }
    return result;
}

static void function_run_reset(FunctionRun *run)
{
    function_text_free(&run->output);
    function_text_free(&run->error);
    *run = (FunctionRun) {0};
}

static bool function_run(char **argv, const char *input, size_t input_size, bool capture_output, bool capture_error, bool merge_error, bool force_c_locale, FunctionRun *run)
{
    *run = (FunctionRun) {0};
    bool result = false;
    int input_pipe[2] = {-1, -1};
    int output_pipe[2] = {-1, -1};
    int error_pipe[2] = {-1, -1};
    int exec_pipe[2] = {-1, -1};
    bool pipes_ok = pipe2(exec_pipe, O_CLOEXEC) == 0;
    if (pipes_ok && input != NULL)
    {
        pipes_ok = pipe2(input_pipe, O_CLOEXEC) == 0;
    }
    if (pipes_ok && capture_output)
    {
        pipes_ok = pipe2(output_pipe, O_CLOEXEC) == 0;
    }
    if (pipes_ok && capture_error && !merge_error)
    {
        pipes_ok = pipe2(error_pipe, O_CLOEXEC) == 0;
    }
    if (!pipes_ok)
    {
        run->spawn_errno = errno;
    }
    pid_t child = pipes_ok ? fork() : -1;
    if (pipes_ok && child < 0)
    {
        run->spawn_errno = errno;
    }
    if (child == 0)
    {
        signal(SIGPIPE, SIG_DFL);
        if (force_c_locale)
        {
            (void)setenv("LC_ALL", "C", 1);
        }
        bool redirects_ok = true;
        if (input != NULL && dup2(input_pipe[0], STDIN_FILENO) < 0)
        {
            redirects_ok = false;
        }
        if (capture_output && dup2(output_pipe[1], STDOUT_FILENO) < 0)
        {
            redirects_ok = false;
        }
        if (capture_error)
        {
            int target = merge_error ? output_pipe[1] : error_pipe[1];
            if (dup2(target, STDERR_FILENO) < 0)
            {
                redirects_ok = false;
            }
        }
        if (input != NULL)
        {
            close(input_pipe[0]);
            close(input_pipe[1]);
        }
        if (capture_output)
        {
            close(output_pipe[0]);
            close(output_pipe[1]);
        }
        if (capture_error && !merge_error)
        {
            close(error_pipe[0]);
            close(error_pipe[1]);
        }
        close(exec_pipe[0]);
        if (redirects_ok)
        {
            execvp(argv[0], argv);
        }
        int code = redirects_ok ? errno : EIO;
        ssize_t written = write(exec_pipe[1], &code, sizeof(code));
        (void)written;
        close(exec_pipe[1]);
        _exit(127);
    }
    if (pipes_ok && child > 0)
    {
        if (input != NULL)
        {
            close(input_pipe[0]);
            input_pipe[0] = -1;
        }
        if (capture_output)
        {
            close(output_pipe[1]);
            output_pipe[1] = -1;
        }
        if (capture_error && !merge_error)
        {
            close(error_pipe[1]);
            error_pipe[1] = -1;
        }
        function_close_descriptor(&exec_pipe[1]);
        int input_fd = input != NULL ? input_pipe[1] : -1;
        int output_fd = capture_output ? output_pipe[0] : -1;
        int error_fd = capture_error && !merge_error ? error_pipe[0] : -1;
        input_pipe[1] = -1;
        output_pipe[0] = -1;
        error_pipe[0] = -1;
        if (input != NULL && input_size == 0)
        {
            function_close_descriptor(&input_fd);
        }
        bool descriptors_ok = function_set_nonblocking(input_fd) && function_set_nonblocking(output_fd) && function_set_nonblocking(error_fd);
        bool loop_ok = descriptors_ok;
        size_t input_offset = 0;
        char buffer[65536];
        while (loop_ok && (input_fd >= 0 || output_fd >= 0 || error_fd >= 0))
        {
            struct pollfd poll_fds[3];
            poll_fds[0] = (struct pollfd) { .fd = input_fd, .events = POLLOUT };
            poll_fds[1] = (struct pollfd) { .fd = output_fd, .events = POLLIN };
            poll_fds[2] = (struct pollfd) { .fd = error_fd, .events = POLLIN };
            int ready = poll(poll_fds, 3, -1);
            if (ready < 0 && errno == EINTR)
            {
                continue;
            }
            loop_ok = ready >= 0;
            if (loop_ok && input_fd >= 0 && poll_fds[0].revents != 0)
            {
                if ((poll_fds[0].revents & POLLOUT) != 0)
                {
                    ssize_t written = write(input_fd, input + input_offset, input_size - input_offset);
                    if (written > 0)
                    {
                        input_offset += (size_t)written;
                        if (input_offset == input_size)
                        {
                            function_close_descriptor(&input_fd);
                        }
                    }
                    else if (written < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)
                    {
                        function_close_descriptor(&input_fd);
                    }
                }
                else if ((poll_fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
                {
                    function_close_descriptor(&input_fd);
                }
            }
            if (loop_ok && output_fd >= 0 && poll_fds[1].revents != 0)
            {
                if ((poll_fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
                {
                    ssize_t got = read(output_fd, buffer, sizeof(buffer));
                    if (got > 0)
                    {
                        loop_ok = function_text_append(&run->output, buffer, (size_t)got);
                    }
                    else if (got == 0)
                    {
                        function_close_descriptor(&output_fd);
                    }
                    else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)
                    {
                        loop_ok = false;
                    }
                }
                else if ((poll_fds[1].revents & POLLNVAL) != 0)
                {
                    loop_ok = false;
                }
            }
            if (loop_ok && error_fd >= 0 && poll_fds[2].revents != 0)
            {
                if ((poll_fds[2].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
                {
                    ssize_t got = read(error_fd, buffer, sizeof(buffer));
                    if (got > 0)
                    {
                        loop_ok = function_text_append(&run->error, buffer, (size_t)got);
                    }
                    else if (got == 0)
                    {
                        function_close_descriptor(&error_fd);
                    }
                    else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)
                    {
                        loop_ok = false;
                    }
                }
                else if ((poll_fds[2].revents & POLLNVAL) != 0)
                {
                    loop_ok = false;
                }
            }
        }
        function_close_descriptor(&input_fd);
        function_close_descriptor(&output_fd);
        function_close_descriptor(&error_fd);
        if (!loop_ok)
        {
            if (run->spawn_errno == 0)
            {
                run->spawn_errno = errno != 0 ? errno : EIO;
            }
            kill(child, SIGTERM);
        }
        int status = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            if (WIFEXITED(status))
            {
                run->status = WEXITSTATUS(status);
            }
            else if (WIFSIGNALED(status))
            {
                run->status = -WTERMSIG(status);
            }
            else
            {
                run->status = -1;
            }
        }
        if (exec_pipe[0] >= 0)
        {
            int code = 0;
            ssize_t got = read(exec_pipe[0], &code, sizeof(code));
            if (got == (ssize_t)sizeof(code))
            {
                run->exec_errno = code;
            }
        }
        result = loop_ok && descriptors_ok && waited == child;
    }
    function_close_descriptor(&input_pipe[0]);
    function_close_descriptor(&input_pipe[1]);
    function_close_descriptor(&output_pipe[0]);
    function_close_descriptor(&output_pipe[1]);
    function_close_descriptor(&error_pipe[0]);
    function_close_descriptor(&error_pipe[1]);
    function_close_descriptor(&exec_pipe[0]);
    function_close_descriptor(&exec_pipe[1]);
    return result;
}

static bool function_command_error(const char *name, const FunctionRun *run, bool spawned, FunctionText *error)
{
    bool result = false;
    if (!spawned)
    {
        int code = run->spawn_errno;
        result = function_set_error(error, "%s: %s", name, strerror(code != 0 ? code : EIO));
    }
    else if (run->exec_errno != 0)
    {
        result = function_set_error(error, "%s: %s", name, strerror(run->exec_errno));
    }
    return result;
}

static void function_parse_symbol_line(const char *line, size_t length, const char *symbol, bool *matched, uint64_t *address_out, uint64_t *size_out, const char **section_out, size_t *section_length_out)
{
    *matched = false;
    size_t position = 0;
    while (position < length && function_is_lower_hex(line[position]))
    {
        ++position;
    }
    uint64_t address = 0;
    bool address_ok = position > 0 && position < length && isspace((unsigned char)line[position]) && function_parse_hex_digits(line, 0, position, &address);
    if (address_ok)
    {
        while (position < length && isspace((unsigned char)line[position]))
        {
            ++position;
        }
        bool searching = true;
        while (searching && position < length)
        {
            size_t found = position;
            bool candidate = false;
            while (!candidate && found < length)
            {
                bool boundary = found == 0 || !function_is_word(line[found - 1]);
                candidate = line[found] == 'F' && boundary && found + 1 < length && isspace((unsigned char)line[found + 1]);
                if (!candidate)
                {
                    ++found;
                }
            }
            if (!candidate)
            {
                searching = false;
            }
            else
            {
                size_t cursor = found + 1;
                size_t whitespace = cursor;
                while (cursor < length && isspace((unsigned char)line[cursor]))
                {
                    ++cursor;
                }
                bool candidate_ok = cursor > whitespace && cursor < length;
                size_t section_start = cursor;
                size_t section_end = cursor;
                if (candidate_ok)
                {
                    while (cursor < length && !isspace((unsigned char)line[cursor]))
                    {
                        ++cursor;
                    }
                    section_end = cursor;
                    whitespace = cursor;
                    while (cursor < length && isspace((unsigned char)line[cursor]))
                    {
                        ++cursor;
                    }
                    candidate_ok = cursor > whitespace && cursor < length;
                }
                size_t size_start = cursor;
                size_t size_end = cursor;
                uint64_t size = 0;
                if (candidate_ok)
                {
                    while (cursor < length && function_is_lower_hex(line[cursor]))
                    {
                        ++cursor;
                    }
                    size_end = cursor;
                    whitespace = cursor;
                    while (cursor < length && isspace((unsigned char)line[cursor]))
                    {
                        ++cursor;
                    }
                    candidate_ok = size_end > size_start && cursor > whitespace && function_parse_hex_digits(line, size_start, size_end, &size);
                }
                if (candidate_ok)
                {
                    const char *const visibility[] = {".hidden", ".internal", ".protected"};
                    bool visibility_matched = false;
                    for (size_t i = 0; i < sizeof(visibility) / sizeof(*visibility) && !visibility_matched; ++i)
                    {
                        size_t token_length = strlen(visibility[i]);
                        if (cursor + token_length + 1 < length && memcmp(line + cursor, visibility[i], token_length) == 0 && line[cursor + token_length] == ' ')
                        {
                            cursor += token_length + 1;
                            visibility_matched = true;
                        }
                    }
                }
                bool fields_ok = candidate_ok && cursor < length;
                if (fields_ok)
                {
                    size_t name_length = length - cursor;
                    bool same_name = name_length == strlen(symbol) && memcmp(line + cursor, symbol, name_length) == 0;
                    if (same_name)
                    {
                        *matched = true;
                        *address_out = address;
                        *size_out = size;
                        *section_out = line + section_start;
                        *section_length_out = section_end - section_start;
                    }
                    searching = false;
                }
                else
                {
                    position = found + 1;
                }
            }
        }
    }
}

static bool function_find_symbol(const FunctionText *table, const char *symbol, uint64_t *start_out, uint64_t *size_out, FunctionText *section, size_t *found_out, FunctionText *error)
{
    bool result = true;
    size_t found = 0;
    uint64_t start = 0;
    uint64_t size = 0;
    size_t offset = 0;
    const char *line = NULL;
    size_t line_length = 0;
    while (result && function_next_line(table, &offset, &line, &line_length))
    {
        bool matched = false;
        uint64_t address = 0;
        uint64_t symbol_size = 0;
        const char *section_bytes = NULL;
        size_t section_length = 0;
        function_parse_symbol_line(line, line_length, symbol, &matched, &address, &symbol_size, &section_bytes, &section_length);
        if (matched)
        {
            ++found;
            if (found == 1)
            {
                start = address;
                size = symbol_size;
                result = function_text_set(section, section_bytes, section_length);
                if (!result)
                {
                    function_set_error(error, "out of memory");
                }
            }
        }
    }
    if (result)
    {
        *start_out = start;
        *size_out = size;
        *found_out = found;
    }
    return result;
}

static bool function_parse_instruction_line(const char *line, size_t length, uint64_t *address_out, unsigned char *bytes_out, size_t *count_out)
{
    bool result = false;
    size_t position = 0;
    while (position < length && isspace((unsigned char)line[position]))
    {
        ++position;
    }
    size_t address_start = position;
    while (position < length && function_is_lower_hex(line[position]))
    {
        ++position;
    }
    size_t address_end = position;
    uint64_t address = 0;
    bool prefix_ok = address_end > address_start && position + 1 < length && line[position] == ':' && line[position + 1] == '\t' && function_parse_hex_digits(line, address_start, address_end, &address);
    if (prefix_ok)
    {
        position += 2;
        size_t count = 0;
        bool bytes_ok = true;
        while (position + 2 < length && function_is_lower_hex(line[position]) && function_is_lower_hex(line[position + 1]) && line[position + 2] == ' ')
        {
            if (count < FUNCTION_INSTRUCTION_BYTES)
            {
                bytes_out[count] = (unsigned char)((function_hex_value(line[position]) << 4) | function_hex_value(line[position + 1]));
                ++count;
            }
            else
            {
                bytes_ok = false;
            }
            position += 3;
        }
        if (bytes_ok && count > 0)
        {
            while (position < length && line[position] == ' ')
            {
                ++position;
            }
            if (position < length && line[position] == '\t')
            {
                *address_out = address;
                *count_out = count;
                result = true;
            }
        }
    }
    return result;
}

static bool function_parse_listing(const FunctionText *listing, uint64_t start, uint64_t size, FunctionInstruction **instructions_out, size_t *count_out, FunctionText *error)
{
    bool result = true;
    FunctionInstruction *instructions = NULL;
    size_t count = 0;
    size_t capacity = 0;
    uint64_t position = start;
    uint64_t expected = start;
    size_t offset = 0;
    const char *line = NULL;
    size_t line_length = 0;
    while (result && function_next_line(listing, &offset, &line, &line_length))
    {
        uint64_t address = 0;
        unsigned char bytes[FUNCTION_INSTRUCTION_BYTES];
        size_t byte_count = 0;
        if (function_parse_instruction_line(line, line_length, &address, bytes, &byte_count))
        {
            if (address != expected)
            {
                function_set_error(error, "non-contiguous disassembly at 0x%llx", (unsigned long long)address);
                result = false;
            }
            else if (byte_count > UINT64_MAX - expected)
            {
                function_set_error(error, "disassembly address overflow");
                result = false;
            }
            else
            {
                if (count == capacity)
                {
                    size_t next_capacity = capacity == 0 ? 16 : capacity * 2;
                    FunctionInstruction *grown = next_capacity >= capacity ? realloc(instructions, next_capacity * sizeof(*instructions)) : NULL;
                    if (grown == NULL)
                    {
                        function_set_error(error, "out of memory");
                        result = false;
                    }
                    else
                    {
                        instructions = grown;
                        capacity = next_capacity;
                    }
                }
                if (result)
                {
                    instructions[count].address = address;
                    memcpy(instructions[count].bytes, bytes, byte_count);
                    instructions[count].size = byte_count;
                    ++count;
                    expected += byte_count;
                    position = expected;
                }
            }
        }
    }
    if (result)
    {
        uint64_t decoded = position >= start ? position - start : 0;
        if (position != start + size)
        {
            function_set_error(error, "decoded %llu of %llu symbol bytes", (unsigned long long)decoded, (unsigned long long)size);
            result = false;
        }
    }
    if (result)
    {
        *instructions_out = instructions;
        *count_out = count;
    }
    else
    {
        free(instructions);
    }
    return result;
}

static bool function_analyze(const char *binary, const char *symbol, FunctionInstruction **instructions_out, size_t *count_out, FunctionText *error)
{
    bool result = false;
    FunctionRun run = {0};
    FunctionText section = {0};
    FunctionInstruction *instructions = NULL;
    size_t instruction_count = 0;
    char *format_arguments[] = {"objdump", "-f", "--", (char *)binary, NULL};
    bool spawned = function_run(format_arguments, NULL, 0, true, false, false, true, &run);
    bool format_ok = spawned && run.exec_errno == 0 && run.status == 0 && function_text_contains(&run.output, "file format elf64-x86-64");
    if (!spawned || run.exec_errno != 0)
    {
        function_command_error("objdump", &run, spawned, error);
    }
    else if (run.status != 0)
    {
        function_set_error(error, "objdump returned exit status %d", run.status);
    }
    else if (!format_ok)
    {
        function_set_error(error, "%s is not an x86-64 ELF object or executable", binary);
    }
    bool stage_ok = format_ok;
    function_run_reset(&run);
    if (stage_ok)
    {
        char *table_arguments[] = {"objdump", "-t", "--", (char *)binary, NULL};
        spawned = function_run(table_arguments, NULL, 0, true, false, false, true, &run);
        if (!spawned || run.exec_errno != 0)
        {
            function_command_error("objdump", &run, spawned, error);
            stage_ok = false;
        }
        else if (run.status != 0)
        {
            function_set_error(error, "objdump returned exit status %d", run.status);
            stage_ok = false;
        }
    }
    if (stage_ok)
    {
        uint64_t start = 0;
        uint64_t size = 0;
        size_t found = 0;
        stage_ok = function_find_symbol(&run.output, symbol, &start, &size, &section, &found, error);
        if (stage_ok && (found != 1 || size == 0))
        {
            function_set_error(error, "need one defined, sized function named '%s' (found %zu). Inspect nm -nS or use its unstripped .o", symbol, found);
            stage_ok = false;
        }
        if (stage_ok && size > UINT64_MAX - start)
        {
            function_set_error(error, "function address range overflows");
            stage_ok = false;
        }
        if (stage_ok)
        {
            function_run_reset(&run);
            char start_argument[64];
            char stop_argument[64];
            int start_size = snprintf(start_argument, sizeof(start_argument), "--start-address=%llu", (unsigned long long)start);
            int stop_size = snprintf(stop_argument, sizeof(stop_argument), "--stop-address=%llu", (unsigned long long)(start + size));
            bool arguments_ok = start_size > 0 && (size_t)start_size < sizeof(start_argument) && stop_size > 0 && (size_t)stop_size < sizeof(stop_argument);
            if (!arguments_ok)
            {
                function_set_error(error, "function address range does not fit objdump arguments");
                stage_ok = false;
            }
            if (stage_ok)
            {
                char *listing_arguments[] = {"objdump", "-drwz", "-Mintel", "-j", section.bytes, start_argument, stop_argument, "--", (char *)binary, NULL};
                spawned = function_run(listing_arguments, NULL, 0, true, false, false, true, &run);
                if (!spawned || run.exec_errno != 0)
                {
                    function_command_error("objdump", &run, spawned, error);
                    stage_ok = false;
                }
                else if (run.status != 0)
                {
                    function_set_error(error, "objdump returned exit status %d", run.status);
                    stage_ok = false;
                }
            }
            if (stage_ok)
            {
                bool printed = fwrite(run.output.bytes, 1, run.output.length, stdout) == run.output.length && fputc('\n', stdout) != EOF && fflush(stdout) == 0;
                if (!printed)
                {
                    function_set_error(error, "could not write disassembly");
                    stage_ok = false;
                }
            }
            if (stage_ok)
            {
                stage_ok = function_parse_listing(&run.output, start, size, &instructions, &instruction_count, error);
            }
        }
    }
    function_run_reset(&run);
    function_text_free(&section);
    if (stage_ok)
    {
        *instructions_out = instructions;
        *count_out = instruction_count;
        result = true;
    }
    else
    {
        free(instructions);
    }
    return result;
}

static bool function_help_has_cpu(const FunctionText *help, const char *cpu)
{
    bool result = false;
    size_t cpu_length = strlen(cpu);
    size_t offset = 0;
    const char *line = NULL;
    size_t line_length = 0;
    while (!result && function_next_line(help, &offset, &line, &line_length))
    {
        size_t position = 0;
        while (position < line_length && isspace((unsigned char)line[position]))
        {
            ++position;
        }
        if (cpu_length <= line_length - position && memcmp(line + position, cpu, cpu_length) == 0)
        {
            position += cpu_length;
            size_t whitespace = position;
            while (position < line_length && isspace((unsigned char)line[position]))
            {
                ++position;
            }
            result = position > whitespace && position < line_length && line[position] == '-';
        }
    }
    return result;
}

static bool function_mca(const char *cpu, const FunctionInstruction *instructions, size_t count, FunctionText *error)
{
    bool result = false;
    const char *mc = getenv("LLVM_MC");
    const char *mca = getenv("LLVM_MCA");
    mc = mc != NULL ? mc : "llvm-mc";
    mca = mca != NULL ? mca : "llvm-mca";
    FunctionRun run = {0};
    char *help_arguments[] = {(char *)mca, "-mtriple=x86_64", "-mcpu=help", NULL};
    bool spawned = function_run(help_arguments, NULL, 0, true, true, true, false, &run);
    bool help_ok = spawned && run.exec_errno == 0 && function_help_has_cpu(&run.output, cpu);
    if (!spawned || run.exec_errno != 0)
    {
        function_command_error(mca, &run, spawned, error);
    }
    else if (!help_ok)
    {
        function_set_error(error, "%s has no %s model", mca, cpu);
    }
    function_run_reset(&run);
    FunctionText encoded = {0};
    bool encode_ok = help_ok;
    for (size_t i = 0; encode_ok && i < count; ++i)
    {
        for (size_t j = 0; encode_ok && j < instructions[i].size; ++j)
        {
            if (j != 0)
            {
                encode_ok = function_text_append_char(&encoded, ' ');
            }
            if (encode_ok)
            {
                encode_ok = function_text_append_format(&encoded, "0x%02x", instructions[i].bytes[j]);
            }
        }
        if (encode_ok)
        {
            encode_ok = function_text_append_char(&encoded, '\n');
        }
    }
    if (help_ok && !encode_ok)
    {
        function_set_error(error, "out of memory");
    }
    bool mc_ok = help_ok && encode_ok;
    if (mc_ok)
    {
        char *mc_arguments[] = {(char *)mc, "--disassemble", "--triple=x86_64", NULL};
        spawned = function_run(mc_arguments, encoded.bytes, encoded.length, true, true, false, false, &run);
        if (!spawned || run.exec_errno != 0)
        {
            function_command_error(mc, &run, spawned, error);
            mc_ok = false;
        }
        else if (run.status != 0)
        {
            function_set_error(error, "%s returned non-zero exit status %d", mc, run.status);
            mc_ok = false;
        }
        else if (function_text_has_non_space(&run.error))
        {
            function_set_error(error, "%s could not decode the full symbol cleanly:\n", mc);
            bool appended = function_text_append(error, run.error.bytes, run.error.length);
            (void)appended;
            mc_ok = false;
        }
    }
    if (mc_ok)
    {
        int header_size = fprintf(stdout, "LLVM scheduling model %s (static instruction tables)\n", cpu);
        bool header_ok = header_size > 0 && fflush(stdout) == 0;
        if (!header_ok)
        {
            function_set_error(error, "could not write LLVM scheduling header");
            mc_ok = false;
        }
    }
    FunctionRun final_run = {0};
    if (mc_ok)
    {
        char model[64];
        int model_size = snprintf(model, sizeof(model), "-mcpu=%s", cpu);
        bool model_ok = model_size > 0 && (size_t)model_size < sizeof(model);
        if (!model_ok)
        {
            function_set_error(error, "CPU model name is too long");
            mc_ok = false;
        }
        if (mc_ok)
        {
            char *mca_arguments[] = {(char *)mca, "-mtriple=x86_64", model, "--instruction-tables", NULL};
            spawned = function_run(mca_arguments, run.output.bytes, run.output.length, false, false, false, false, &final_run);
            if (!spawned || final_run.exec_errno != 0)
            {
                function_command_error(mca, &final_run, spawned, error);
                mc_ok = false;
            }
            else if (final_run.status != 0)
            {
                function_set_error(error, "%s returned non-zero exit status %d", mca, final_run.status);
                mc_ok = false;
            }
        }
    }
    function_run_reset(&final_run);
    function_run_reset(&run);
    function_text_free(&encoded);
    result = help_ok && encode_ok && mc_ok;
    return result;
}

static const char function_uops_script[] =
    "import sys\n"
    "import xml.etree.ElementTree as ET\n"
    "try:\n"
    "    import xed\n"
    "    if not hasattr(xed, 'matchXMLAttributes'):\n"
    "        raise ValueError('--uops needs the xed module from XED-to-XML')\n"
    "    path = sys.argv[1]\n"
    "    instructions = []\n"
    "    for line in sys.stdin:\n"
    "        parts = line.split()\n"
    "        if len(parts) == 2:\n"
    "            instructions.append((int(parts[0], 16), bytes.fromhex(parts[1])))\n"
    "    decoded = []\n"
    "    forms = {}\n"
    "    for address, data in instructions:\n"
    "        rows = xed.disasHex(data.hex())\n"
    "        inst = rows[0] if len(rows) == 1 and rows[0]['opcode'].lower() == data.hex() else None\n"
    "        if inst:\n"
    "            forms.setdefault(inst['iform'], [])\n"
    "        decoded.append((address, inst))\n"
    "    for event, node in ET.iterparse(path, events=('start', 'end')):\n"
    "        if node.tag == 'root' and event == 'start':\n"
    "            print(f\"uops.info measurements (https://uops.info/xml.html, {node.get('date', 'undated XML')}) from {path}\")\n"
    "        if node.tag == 'instruction' and event == 'end':\n"
    "            if node.get('iform') in forms:\n"
    "                measurements = {}\n"
    "                for arch in ('ZEN4', 'ZEN5'):\n"
    "                    measure = node.find(f\"architecture[@name='{arch}']/measurement\")\n"
    "                    if measure is not None:\n"
    "                        measurements[arch] = (dict(measure.attrib), [dict(lat.attrib) for lat in measure.findall('latency')])\n"
    "                forms[node.attrib['iform']].append((dict(node.attrib), measurements))\n"
    "            node.clear()\n"
    "    print('TP_loop and TP_unrolled are measured cycles/instruction. Latencies use XML operand indices and cycles.')\n"
    "    for address, inst in decoded:\n"
    "        if inst is None:\n"
    "            print(f'{address:#x}  unavailable (XED could not decode these bytes)')\n"
    "            continue\n"
    "        matches = [row for row in forms[inst['iform']] if xed.matchXMLAttributes(inst, row[0])]\n"
    "        if len(matches) != 1:\n"
    "            print(f\"{address:#x}  {inst['asm']}  unavailable ({len(matches)} XML form matches)\")\n"
    "            continue\n"
    "        attributes, measurements = matches[0]\n"
    "        print(f\"{address:#x}  {inst['asm']}  [{attributes['string']}]\")\n"
    "        for arch in ('ZEN4', 'ZEN5'):\n"
    "            if arch not in measurements:\n"
    "                print(f'  {arch}  unavailable')\n"
    "                continue\n"
    "            fields, latencies = measurements[arch]\n"
    "            keys = ('uops', 'ports', 'TP_ports', 'TP_loop', 'TP_unrolled')\n"
    "            values = [f'{key}={value}' for key, value in fields.items()\n"
    "                      if any(key == base + suffix for base in keys for suffix in ('', '_same_reg', '_indexed'))]\n"
    "            print(f\"  {arch}  {'  '.join(values)}\")\n"
    "            for lat in latencies:\n"
    "                values = ' '.join(f'{k}={v}' for k, v in lat.items() if k not in ('start_op', 'target_op'))\n"
    "                print(f\"    {lat['start_op']} -> {lat['target_op']}  {values}\")\n"
    "except ImportError as error:\n"
    "    sys.exit(f\"function: XED-to-XML's Python module is required for --uops (see docs/commands/profiling.md)\")\n"
    "except (OSError, ValueError, ET.ParseError) as exc:\n"
    "    sys.exit(f'function: {exc}')\n";

static int function_uops(const char *path, const FunctionInstruction *instructions, size_t count, FunctionText *error)
{
    int result = -1;
    FunctionText input = {0};
    bool input_ok = true;
    for (size_t i = 0; input_ok && i < count; ++i)
    {
        input_ok = function_text_append_format(&input, "%llx ", (unsigned long long)instructions[i].address);
        for (size_t j = 0; input_ok && j < instructions[i].size; ++j)
        {
            input_ok = function_text_append_format(&input, "%02x", instructions[i].bytes[j]);
        }
        if (input_ok)
        {
            input_ok = function_text_append_char(&input, '\n');
        }
    }
    if (!input_ok)
    {
        function_set_error(error, "out of memory");
    }
    FunctionRun run = {0};
    bool spawned = input_ok && function_run((char *[]){"python3", "-c", (char *)function_uops_script, (char *)path, NULL}, input.bytes, input.length, false, false, false, false, &run);
    if (input_ok && (!spawned || run.exec_errno != 0))
    {
        function_command_error("python3", &run, spawned, error);
    }
    else if (input_ok && run.status >= 0)
    {
        result = run.status;
    }
    else if (input_ok)
    {
        function_set_error(error, "python3 terminated by signal %d", -run.status);
    }
    function_run_reset(&run);
    function_text_free(&input);
    return result;
}

static void function_print_usage(FILE *stream)
{
    fputs("usage: function [-h] [--uops instructions.xml] [--mca {znver4,znver5}] binary symbol\n", stream);
}

static void function_print_help(FILE *stream)
{
    function_print_usage(stream);
    fputs("\n"
          "Disassemble one sized ELF function and optionally annotate its instructions.\n"
          "\n"
          "positional arguments:\n"
          "  binary\n"
          "  symbol\n"
          "\n"
          "options:\n"
          "  -h, --help            show this help message and exit\n"
          "  --uops instructions.xml\n"
          "                        annotate instruction forms using XED and uops.info\n"
          "  --mca {znver4,znver5}\n"
          "                        show LLVM instruction tables (repeatable)\n",
          stream);
}

static bool function_mca_append(FunctionArguments *arguments, const char *value)
{
    bool result = false;
    if (arguments->mca_count == arguments->mca_capacity)
    {
        size_t capacity = arguments->mca_capacity == 0 ? 4 : arguments->mca_capacity * 2;
        const char **grown = capacity >= arguments->mca_capacity ? realloc(arguments->mca, capacity * sizeof(*arguments->mca)) : NULL;
        if (grown != NULL)
        {
            arguments->mca = grown;
            arguments->mca_capacity = capacity;
        }
    }
    if (arguments->mca_count < arguments->mca_capacity)
    {
        arguments->mca[arguments->mca_count] = value;
        arguments->mca_count += 1;
        result = true;
    }
    return result;
}

static FunctionParseResult function_parse_arguments(int argc, char **argv, FunctionArguments *arguments, FunctionText *error)
{
    FunctionParseResult result = FUNCTION_PARSE_OK;
    bool help = false;
    bool end_options = false;
    const char *extra = NULL;
    for (int i = 1; i < argc && result == FUNCTION_PARSE_OK && !help; ++i)
    {
        const char *argument = argv[i];
        if (!end_options && strcmp(argument, "--") == 0)
        {
            end_options = true;
        }
        else if (!end_options && (strcmp(argument, "-h") == 0 || strcmp(argument, "--help") == 0))
        {
            help = true;
        }
        else if (!end_options && argument[0] == '-' && argument[1] != '\0')
        {
            bool uops_option = strncmp(argument, "--uops", 6) == 0 && (argument[6] == '\0' || argument[6] == '=');
            bool mca_option = strncmp(argument, "--mca", 5) == 0 && (argument[5] == '\0' || argument[5] == '=');
            if (uops_option)
            {
                const char *value = argument[6] == '=' ? argument + 7 : (i + 1 < argc ? argv[++i] : NULL);
                if (value == NULL)
                {
                    function_set_error(error, "argument --uops: expected one argument");
                    result = FUNCTION_PARSE_ERROR;
                }
                else
                {
                    arguments->uops = value;
                }
            }
            else if (mca_option)
            {
                const char *value = argument[5] == '=' ? argument + 6 : (i + 1 < argc ? argv[++i] : NULL);
                if (value == NULL)
                {
                    function_set_error(error, "argument --mca: expected one argument");
                    result = FUNCTION_PARSE_ERROR;
                }
                else if (strcmp(value, "znver4") != 0 && strcmp(value, "znver5") != 0)
                {
                    function_set_error(error, "argument --mca: invalid choice: '%s' (choose from 'znver4', 'znver5')", value);
                    result = FUNCTION_PARSE_ERROR;
                }
                else if (!function_mca_append(arguments, value))
                {
                    function_set_error(error, "out of memory");
                    result = FUNCTION_PARSE_ERROR;
                }
            }
            else
            {
                function_set_error(error, "unrecognized arguments: %s", argument);
                result = FUNCTION_PARSE_ERROR;
            }
        }
        else if (arguments->binary == NULL)
        {
            arguments->binary = argument;
        }
        else if (arguments->symbol == NULL)
        {
            arguments->symbol = argument;
        }
        else if (extra == NULL)
        {
            extra = argument;
        }
    }
    if (result == FUNCTION_PARSE_OK && !help)
    {
        if (extra != NULL)
        {
            function_set_error(error, "unrecognized arguments: %s", extra);
            result = FUNCTION_PARSE_ERROR;
        }
        else if (arguments->binary == NULL || arguments->symbol == NULL)
        {
            function_set_error(error, "the following arguments are required: %s", arguments->binary == NULL ? (arguments->symbol == NULL ? "binary, symbol" : "binary") : "symbol");
            result = FUNCTION_PARSE_ERROR;
        }
    }
    if (result == FUNCTION_PARSE_OK && help)
    {
        result = FUNCTION_PARSE_HELP;
    }
    return result;
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    FunctionArguments arguments = {0};
    FunctionText error = {0};
    FunctionInstruction *instructions = NULL;
    size_t instruction_count = 0;
    int exit_code = 1;
    FunctionParseResult parsed = function_parse_arguments(argc, argv, &arguments, &error);
    if (parsed == FUNCTION_PARSE_HELP)
    {
        function_print_help(stdout);
        exit_code = 0;
    }
    else if (parsed == FUNCTION_PARSE_ERROR)
    {
        function_print_usage(stderr);
        fprintf(stderr, "function: error: %s\n", error.bytes != NULL ? error.bytes : "invalid arguments");
        exit_code = 2;
    }
    else
    {
        bool ok = function_analyze(arguments.binary, arguments.symbol, &instructions, &instruction_count, &error);
        bool continue_work = ok;
        bool succeeded = ok;
        if (!ok)
        {
            fprintf(stderr, "function: %s\n", error.bytes != NULL ? error.bytes : "out of memory");
        }
        if (continue_work && arguments.uops != NULL)
        {
            int status = function_uops(arguments.uops, instructions, instruction_count, &error);
            if (status < 0)
            {
                fprintf(stderr, "function: %s\n", error.bytes != NULL ? error.bytes : "could not run python3");
                continue_work = false;
                succeeded = false;
            }
            else if (status != 0)
            {
                exit_code = status;
                continue_work = false;
                succeeded = false;
            }
        }
        if (continue_work)
        {
            bool mca_ok = true;
            for (size_t i = 0; i < arguments.mca_count && mca_ok; ++i)
            {
                mca_ok = function_mca(arguments.mca[i], instructions, instruction_count, &error);
            }
            if (!mca_ok)
            {
                fprintf(stderr, "function: %s\n", error.bytes != NULL ? error.bytes : "LLVM analysis failed");
                exit_code = 1;
                succeeded = false;
            }
        }
        if (succeeded)
        {
            exit_code = 0;
        }
    }
    free(instructions);
    free(arguments.mca);
    function_text_free(&error);
    return exit_code;
}
