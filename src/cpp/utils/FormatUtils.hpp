#pragma once

#include <array>
#include <format>

#define F_ std::format

#define SS_(bufSz, ...) \
    [&, _my_buf = std::array<char, bufSz>{}]() mutable -> std::string_view \
    { \
        const auto res = std::format_to_n(_my_buf.begin(), _my_buf.size(), __VA_ARGS__); \
        return { &_my_buf.front(), (res.size <= _my_buf.size()) ? res.size : _my_buf.size() }; \
    }()

#define S_(...) SS_(128u, __VA_ARGS__)
