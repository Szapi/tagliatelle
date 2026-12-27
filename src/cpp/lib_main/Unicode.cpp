#include "Unicode.hpp"

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

#include "unicode/ubrk.h"
#include "unicode/ustring.h"
#include "unicode/utf16.h"
#include "unicode/utf8.h"

namespace tagl
{

namespace
{

    constexpr UChar32 ReplacementCharacter = 0xFFFD;

    void Check(const UErrorCode error)
    {
        if (U_FAILURE(error))
            throw std::runtime_error(std::string{"ICU error: "} + u_errorName(error));
    }

    // ICU uses 32-bit lengths
    template<class Char>
    int32_t IcuLength(const std::basic_string_view<Char> text)
    {
        if (text.size() > static_cast<std::size_t>(std::numeric_limits<int32_t>::max()))
            throw std::length_error("The text is too long");
        return static_cast<int32_t>(text.size());
    }

} // namespace

bool ReplaceInvalidUtf8(std::string_view& text, std::string& buffer)
{
    const auto length = IcuLength(text);
    bool    replaced = false;
    int32_t copied   = 0; // The buffer contains everything before this position if there was anything to replace
    for (int32_t pos = 0; pos < length;)
    {
        const auto start = pos;
        UChar32 codePoint;
        U8_NEXT(text.data(), pos, length, codePoint);
        if (codePoint >= 0) [[likely]]
            continue;

        if (!replaced)
            buffer.clear();
        replaced = true;
        buffer.append(text, copied, start - copied).append("\xEF\xBF\xBD"); // U+FFFD
        copied = pos;
    }

    if (replaced)
        text = buffer.append(text, copied);
    return replaced;
}

std::u16string_view ConvertToUtf16(const std::string_view utf8, std::u16string& buffer)
{
    const auto utf8Length = IcuLength(utf8);
    auto error = U_ZERO_ERROR;
    // UTF-16 never needs more code units than UTF-8
    buffer.resize_and_overwrite(utf8.size(), [&](char16_t* const data, const std::size_t size)
    {
        int32_t length = 0;
        if (utf8Length != 0)
            u_strFromUTF8WithSub(data, static_cast<int32_t>(size), &length, utf8.data(), utf8Length,
                                 ReplacementCharacter, nullptr, &error);
        return U_SUCCESS(error) ? length : 0;
    });
    Check(error);
    return buffer;
}

std::size_t Utf8Size(const std::u16string_view text)
{
    std::size_t size = 0;
    for (const auto unit : text)
    {
        if (unit < 0x80)
            size += 1;
        else if (unit < 0x800 || U16_IS_SURROGATE(unit)) // A surrogate pair takes 4 bytes
            size += 2;
        else
            size += 3;
    }
    return size;
}

void GraphemeTruncator::Close::operator()(UBreakIterator* const it) const
{
    ubrk_close(it);
}

GraphemeTruncator::GraphemeTruncator()
{
    auto error = U_ZERO_ERROR;
    graphemes.reset(ubrk_open(UBRK_CHARACTER, "", nullptr, 0, &error));
    Check(error);
}

std::u16string_view GraphemeTruncator::Truncate(const std::u16string_view text, const std::size_t maxBytes)
{
    const auto maxLength = maxBytes / sizeof(char16_t);
    if (text.size() <= maxLength) [[likely]]
        return text;

    auto error = U_ZERO_ERROR;
    ubrk_setText(graphemes.get(), text.data(), IcuLength(text), &error);
    Check(error);

    auto limit = static_cast<int32_t>(maxLength);
    U16_SET_CP_START(text.data(), 0, limit); // ubrk_preceding could skip a boundary from the middle of a surrogate pair
    const auto end = ubrk_isBoundary(graphemes.get(), limit) ? limit : ubrk_preceding(graphemes.get(), limit);
    return text.substr(0, end == UBRK_DONE ? 0 : end);
}

} // namespace tagl
