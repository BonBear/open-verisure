/**
 * @file http_parser.h (host test stub)
 * @brief The method table of the ESP-IDF http_parser that GuardedWebServer uses: a contiguous
 *        enum whose index is the position in the name table. The underlying type is fixed so that
 *        HTTP_ANY (255, outside the table) is a valid value for the sanitizers.
 */

#pragma once

#define HTTP_METHOD_MAP(XX) \
    XX(0, DELETE, DELETE)   \
    XX(1, GET, GET)         \
    XX(2, HEAD, HEAD)       \
    XX(3, POST, POST)       \
    XX(4, PUT, PUT)         \
    XX(5, PATCH, PATCH)     \
    XX(6, OPTIONS, OPTIONS)

enum http_method : int {
#define XX(num, name, string) HTTP_##name = num,
    HTTP_METHOD_MAP(XX)
#undef XX
};
