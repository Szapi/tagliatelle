#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

struct UBreakIterator; // ICU is only included by the source file

namespace tagl
{

    // Replaces each invalid sequence of the text by U+FFFD. Returns false if there is nothing to replace.
    // The new text is a view of the buffer.
    bool ReplaceInvalidUtf8(std::string_view& text, std::string& buffer);

    // Returns a view of the buffer. Invalid sequences are converted to U+FFFD.
    [[nodiscard]] std::u16string_view ConvertToUtf16(std::string_view utf8, std::u16string& buffer);

    // The number of bytes that a valid UTF-16 text takes as UTF-8
    [[nodiscard]] std::size_t Utf8Size(std::u16string_view text);

    // Shortens texts without splitting graphemes (user-perceived characters).
    // An object can only be used by one thread at a time.
    class GraphemeTruncator
    {
    public:
        GraphemeTruncator();

        // Returns the longest part from the beginning of the text that fits into the limit and ends at a grapheme
        // boundary. This is empty if not even the first grapheme fits.
        [[nodiscard]] std::u16string_view Truncate(std::u16string_view text, std::size_t maxBytes);

    private:
        struct Close { void operator()(UBreakIterator* it) const; };
        std::unique_ptr<UBreakIterator, Close> graphemes;
    };

} // namespace tagl
