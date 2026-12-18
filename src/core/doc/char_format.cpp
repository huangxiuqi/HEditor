#include "core/doc/api/char_format.h"

namespace heditor {

CharFormat mergeCharFormat(const CharFormat& under, const CharFormat& over) {
    CharFormat out = under;
    if (over.bold.has_value()) out.bold = over.bold;
    if (over.italic.has_value()) out.italic = over.italic;
    if (over.underline.has_value()) out.underline = over.underline;
    if (over.underline_color.has_value()) out.underline_color = over.underline_color;
    if (over.strikeout.has_value()) out.strikeout = over.strikeout;
    if (over.vert_align.has_value()) out.vert_align = over.vert_align;
    if (over.highlight.has_value()) out.highlight = over.highlight;
    if (over.font_index.has_value()) out.font_index = over.font_index;
    if (over.size.has_value()) out.size = over.size;
    if (over.color.has_value()) out.color = over.color;
    if (over.letter_spacing.has_value()) out.letter_spacing = over.letter_spacing;
    if (over.link.has_value()) out.link = over.link;
    return out;
}

CharFormat intersectCharFormat(const CharFormat& a, const CharFormat& b) {
    CharFormat out = a;
    auto keep = [](auto& x, const auto& y) {
        if (!(x == y)) x.reset();
    };
    keep(out.bold, b.bold);
    keep(out.italic, b.italic);
    keep(out.underline, b.underline);
    keep(out.underline_color, b.underline_color);
    keep(out.strikeout, b.strikeout);
    keep(out.vert_align, b.vert_align);
    keep(out.highlight, b.highlight);
    keep(out.font_index, b.font_index);
    keep(out.size, b.size);
    keep(out.color, b.color);
    keep(out.letter_spacing, b.letter_spacing);
    keep(out.link, b.link);
    return out;
}

}  // namespace heditor
