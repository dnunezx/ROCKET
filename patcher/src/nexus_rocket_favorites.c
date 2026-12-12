/* SPDX-License-Identifier: MIT */
#include "nexus_rocket_favorites.h"
#include <string.h>

static const char complete[] = "# LUNA_FAVORITES_COMPLETE";
static const char playlistPrefix[] = "/@PS1SET/";

static int validPath(const char *path)
{
    if (path[0] != '/' || !path[1])
        return 0;
    const char *component = path + 1;
    for (const char *c = component; ; ++c) {
        if (!*c || *c == '/') {
            size_t length = c - component;
            if (!length || (length == 1 && component[0] == '.') ||
                (length == 2 && component[0] == '.' && component[1] == '.'))
                return 0;
            if (!*c)
                return 1;
            component = c + 1;
        } else if ((unsigned char)*c < 32 || *c == 127 || *c == ':' || *c == '\\') {
            return 0;
        }
    }
}

static int serialPrefix(const char *name, size_t length)
{
    if (length < 11 || name[4] != '_' || name[8] != '.')
        return 0;
    for (unsigned i = 0; i < 11; ++i) {
        char c = name[i];
        if (i < 4 ? c < 'A' || c > 'Z' : i != 4 && i != 8 && (c < '0' || c > '9'))
            return 0;
    }
    return length == 11 || name[11] == ' ' || name[11] == '.' || name[11] == '_';
}

static void setLabel(RocketRingFavorite *entry, const char *path)
{
    memset(entry, 0, sizeof(*entry));
    const char *name = strrchr(path, '/') + 1;
    const char *extension = strrchr(name, '.');
    size_t length = extension && extension != name ? (size_t)(extension - name) : strlen(name);
    if (serialPrefix(name, length)) {
        memcpy(entry->titleId, name, 11);
        if (length > 12) {
            name += 12;
            length -= 12;
        }
    }
    size_t at = 0;
    for (size_t i = 0; i < length && at < sizeof(entry->title) - 1; ++i) {
        unsigned char c = (unsigned char)name[i];
        if ((c & 0xc0) == 0x80)
            continue;
        entry->title[at++] = c >= 32 && c <= 126 ? (char)c : '?';
    }
    if (!at)
        memcpy(entry->title, "Game", sizeof("Game"));
}

int nexusRocketReadFavorites(char *text, size_t size, int staged,
                             RocketRingFavorite *entries, unsigned capacity)
{
    const char *paths[ROCKET_FAVORITES_MAX];
    unsigned count = 0;
    int completed = 0;
    if (size > NEXUS_ROCKET_FAVORITES_BYTES || memchr(text, 0, size))
        return -1;
    if (capacity > ROCKET_FAVORITES_MAX)
        capacity = ROCKET_FAVORITES_MAX;
    text[size] = 0;
    for (char *line = text; line < text + size;) {
        char *newline = strchr(line, '\n');
        char *end = newline ? newline : text + size;
        if (end > line && end[-1] == '\r')
            end[-1] = 0;
        *end = 0;
        if (!strcmp(line, complete)) {
            if (!newline || newline != text + size - 1)
                return -1;
            completed = 1;
            break;
        }
        if (*line && validPath(line) && strncmp(line, playlistPrefix, sizeof(playlistPrefix) - 1)) {
            unsigned i;
            for (i = 0; i < count && strcmp(paths[i], line); ++i) {}
            if (i == count && count < capacity)
                paths[count++] = line;
        }
        if (!newline)
            break;
        line = newline + 1;
    }
    if (staged && !completed)
        return -1;
    for (unsigned i = 0; i < count; ++i)
        setLabel(entries + i, paths[i]);
    return (int)count;
}
