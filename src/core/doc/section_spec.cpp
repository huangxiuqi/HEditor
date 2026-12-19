#include "core/doc/api/section_spec.h"

#include <cctype>

#include "core/doc/enum_names.h"

namespace heditor {

const char* orientationName(Orientation o) {
    switch (o) {
        case Orientation::Portrait:
            return "纵向";
        case Orientation::Landscape:
            return "横向";
    }
    return "（未知）";
}

const char* sectionBreakName(SectionBreak b) {
    switch (b) {
        case SectionBreak::Continuous:
            return "连续";
        case SectionBreak::NextPage:
            return "下一页";
        case SectionBreak::OddPage:
            return "奇数页";
        case SectionBreak::EvenPage:
            return "偶数页";
    }
    return "（未知）";
}

const char* verticalAlignName(VerticalAlign a) {
    switch (a) {
        case VerticalAlign::Top:
            return "上";
        case VerticalAlign::Center:
            return "居中";
        case VerticalAlign::Bottom:
            return "下";
        case VerticalAlign::Both:
            return "两端";
    }
    return "（未知）";
}

const char* pageNumberFormatName(PageNumberFormat f) {
    switch (f) {
        case PageNumberFormat::Arabic:
            return "阿拉伯";
        case PageNumberFormat::RomanUpper:
            return "大写罗马";
        case PageNumberFormat::RomanLower:
            return "小写罗马";
        case PageNumberFormat::Chinese:
            return "中文数字";
    }
    return "（未知）";
}

bool orientationFromName(const std::string& text, Orientation* out) {
    if (out == nullptr) return false;
    const Orientation all[] = {Orientation::Portrait, Orientation::Landscape};
    for (Orientation o : all) {
        if (text == orientationName(o)) {
            *out = o;
            return true;
        }
    }
    return false;
}

bool sectionBreakFromName(const std::string& text, SectionBreak* out) {
    if (out == nullptr) return false;
    const SectionBreak all[] = {SectionBreak::Continuous, SectionBreak::NextPage,
                                SectionBreak::OddPage, SectionBreak::EvenPage};
    for (SectionBreak b : all) {
        if (text == sectionBreakName(b)) {
            *out = b;
            return true;
        }
    }
    return false;
}

bool verticalAlignFromName(const std::string& text, VerticalAlign* out) {
    if (out == nullptr) return false;
    const VerticalAlign all[] = {VerticalAlign::Top, VerticalAlign::Center, VerticalAlign::Bottom,
                                 VerticalAlign::Both};
    for (VerticalAlign a : all) {
        if (text == verticalAlignName(a)) {
            *out = a;
            return true;
        }
    }
    return false;
}

bool pageNumberFormatFromName(const std::string& text, PageNumberFormat* out) {
    if (out == nullptr) return false;
    const PageNumberFormat all[] = {PageNumberFormat::Arabic, PageNumberFormat::RomanUpper,
                                    PageNumberFormat::RomanLower, PageNumberFormat::Chinese};
    for (PageNumberFormat f : all) {
        if (text == pageNumberFormatName(f)) {
            *out = f;
            return true;
        }
    }
    return false;
}

const char* pageNumberFormatKey(PageNumberFormat f) {
    switch (f) {
        case PageNumberFormat::Arabic:
            return "arabic";
        case PageNumberFormat::RomanUpper:
            return "romanUpper";
        case PageNumberFormat::RomanLower:
            return "romanLower";
        case PageNumberFormat::Chinese:
            return "chinese";
    }
    return "arabic";
}

bool pageNumberFormatFromKey(const std::string& key, PageNumberFormat* out) {
    if (out == nullptr) return false;
    const PageNumberFormat all[] = {PageNumberFormat::Arabic, PageNumberFormat::RomanUpper,
                                    PageNumberFormat::RomanLower, PageNumberFormat::Chinese};
    for (PageNumberFormat f : all) {
        if (key == pageNumberFormatKey(f)) {
            *out = f;
            return true;
        }
    }
    return false;
}

int pageNumberAt(const PageNumbering& numbering, int page_index) {
    const int base = numbering.restart ? numbering.start : 1;
    const int value = base + (page_index < 0 ? 0 : page_index);
    return value < 1 ? 1 : value;
}

namespace {

/**
 * 数值转中文读法（1~9999）：十、十一、二十、一百零一、一千零一十。
 * @param value 数值（1..9999）
 * @return 中文数字文本（UTF-8）
 */
std::string chineseDigits(int value) {
    static const char* const kDigits[] = {"零", "一", "二", "三", "四",
                                          "五", "六", "七", "八", "九"};
    static const char* const kUnits[] = {"千", "百", "十", ""};
    const int digits[4] = {(value / 1000) % 10, (value / 100) % 10, (value / 10) % 10, value % 10};
    std::string out;
    bool started = false;
    bool zero_pending = false;
    for (int i = 0; i < 4; ++i) {
        const int d = digits[i];
        if (d == 0) {
            if (started) zero_pending = true;
            continue;
        }
        if (started && zero_pending) {
            out += "零";
            zero_pending = false;
        }
        // 十位开头的"一十"省掉"一"：十、十一……一百一十仍读完整。
        if (!(i == 2 && d == 1 && !started)) out += kDigits[d];
        out += kUnits[i];
        started = true;
    }
    return out.empty() ? std::string("零") : out;
}

/**
 * 数值转罗马数字：标准减式写法，千位用重复的 M；超出 9999 时调用方退回阿拉伯数字。
 * @param value 数值（1..9999）
 * @param upper 是否大写
 * @return 罗马数字文本
 */
std::string romanDigits(int value, bool upper) {
    static const int kValues[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
    static const char* const kSymbols[] = {"M",  "CM", "D",  "CD", "C",  "XC", "L",
                                           "XL", "X",  "IX", "V",  "IV", "I"};
    int left = value;
    std::string out;
    for (size_t i = 0; i < sizeof(kValues) / sizeof(kValues[0]); ++i) {
        while (left >= kValues[i]) {
            out += kSymbols[i];
            left -= kValues[i];
        }
    }
    if (!upper) {
        for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

}  // namespace

std::string formatPageNumber(int value, PageNumberFormat format) {
    const int v = value < 1 ? 1 : value;
    switch (format) {
        case PageNumberFormat::Arabic:
            return std::to_string(v);
        case PageNumberFormat::RomanUpper:
            return v > 9999 ? std::to_string(v) : romanDigits(v, true);
        case PageNumberFormat::RomanLower:
            return v > 9999 ? std::to_string(v) : romanDigits(v, false);
        case PageNumberFormat::Chinese:
            return v > 9999 ? std::to_string(v) : chineseDigits(v);
    }
    return std::to_string(v);
}

bool SectionSpec::sameAs(const SectionSpec& o) const {
    return paper == o.paper && margins == o.margins && gutter == o.gutter &&
           mirror_margins == o.mirror_margins && break_kind == o.break_kind && valign == o.valign &&
           writing_mode.inline_axis == o.writing_mode.inline_axis &&
           writing_mode.block_flow == o.writing_mode.block_flow &&
           writing_mode.orientation == o.writing_mode.orientation && numbering == o.numbering &&
           headers[0] == o.headers[0] && headers[1] == o.headers[1] && headers[2] == o.headers[2] &&
           footers[0] == o.footers[0] && footers[1] == o.footers[1] && footers[2] == o.footers[2] &&
           watermark == o.watermark && extra == o.extra;
}

}  // namespace heditor
