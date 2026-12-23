#include "stemmer.h"
#include <stdint.h>

namespace lab {
namespace {
struct Rule { const char32_t* suffix; size_t length; bool after_a_ya; };

template<size_t N>
constexpr Rule rule(const char32_t (&suffix)[N], bool after_a_ya = false) {
    return {suffix, N - 1, after_a_ya};
}

constexpr Rule gerund[] = {
    rule(U"ившись"), rule(U"ывшись"), rule(U"вшись", true), rule(U"ивши"),
    rule(U"ывши"), rule(U"вши", true), rule(U"ив"), rule(U"ыв"),
    rule(U"в", true)
};
constexpr Rule reflexive[] = {
    rule(U"ся"), rule(U"сь")
};
constexpr Rule adjective[] = {
    rule(U"ими"), rule(U"ыми"), rule(U"его"), rule(U"ого"),
    rule(U"ему"), rule(U"ому"), rule(U"ее"), rule(U"ие"),
    rule(U"ые"), rule(U"ое"), rule(U"ей"), rule(U"ий"),
    rule(U"ый"), rule(U"ой"), rule(U"ем"), rule(U"им"),
    rule(U"ым"), rule(U"ом"), rule(U"их"), rule(U"ых"),
    rule(U"ую"), rule(U"юю"), rule(U"ая"), rule(U"яя"),
    rule(U"ою"), rule(U"ею")
};
constexpr Rule participle[] = {
    rule(U"ивш"), rule(U"ывш"), rule(U"ующ"), rule(U"ем", true),
    rule(U"нн", true), rule(U"вш", true), rule(U"ющ", true), rule(U"щ", true)
};
constexpr Rule verb[] = {
    rule(U"ейте"), rule(U"уйте"), rule(U"ила"), rule(U"ыла"),
    rule(U"ена"), rule(U"ите"), rule(U"или"), rule(U"ыли"),
    rule(U"ило"), rule(U"ыло"), rule(U"ено"), rule(U"ует"),
    rule(U"уют"), rule(U"ены"), rule(U"ить"), rule(U"ыть"),
    rule(U"ишь"), rule(U"ете", true), rule(U"йте", true), rule(U"ешь", true),
    rule(U"нно", true), rule(U"ей"), rule(U"уй"), rule(U"ил"),
    rule(U"ыл"), rule(U"им"), rule(U"ым"), rule(U"ен"),
    rule(U"ят"), rule(U"ит"), rule(U"ыт"), rule(U"ую"),
    rule(U"ла", true), rule(U"на", true), rule(U"ли", true), rule(U"ем", true),
    rule(U"ло", true), rule(U"но", true), rule(U"ет", true), rule(U"ют", true),
    rule(U"ны", true), rule(U"ть", true), rule(U"ю"), rule(U"й", true),
    rule(U"л", true), rule(U"н", true)
};
constexpr Rule noun[] = {
    rule(U"иями"), rule(U"ями"), rule(U"ами"), rule(U"ией"),
    rule(U"иям"), rule(U"ием"), rule(U"иях"), rule(U"ев"),
    rule(U"ов"), rule(U"ие"), rule(U"ье"), rule(U"еи"),
    rule(U"ии"), rule(U"ей"), rule(U"ой"), rule(U"ий"),
    rule(U"ям"), rule(U"ем"), rule(U"ам"), rule(U"ом"),
    rule(U"ах"), rule(U"ях"), rule(U"ию"), rule(U"ью"),
    rule(U"ия"), rule(U"ья"), rule(U"а"), rule(U"е"),
    rule(U"и"), rule(U"й"), rule(U"о"), rule(U"у"),
    rule(U"ы"), rule(U"ь"), rule(U"ю"), rule(U"я")
};
constexpr Rule derivational[] = {
    rule(U"ость"), rule(U"ост")
};
constexpr Rule superlative[] = {
    rule(U"ейше"), rule(U"ейш")
};

// Every accepted Russian letter occupies two UTF-8 bytes. All region
// boundaries below count letters, and are converted to bytes only on return.
char32_t letter(const char* text, size_t index) {
    const auto lead = static_cast<unsigned char>(text[index * 2]);
    const auto tail = static_cast<unsigned char>(text[index * 2 + 1]);
    if ((lead != 0xd0 && lead != 0xd1) || (tail & 0xc0) != 0x80) return 0;
    return static_cast<char32_t>((lead & 0x1f) * 64 + (tail & 0x3f));
}

bool vowel(char32_t c) {
    switch (c) {
    case U'а': case U'е': case U'и': case U'о': case U'у':
    case U'ы': case U'э': case U'ю': case U'я': return true;
    default: return false;
    }
}

size_t region_after_vowel_and_consonant(const char* text, size_t start, size_t count) {
    for (size_t i = start + 1; i < count; ++i)
        if (vowel(letter(text, i - 1)) && !vowel(letter(text, i))) return i + 1;
    return count;
}

template<size_t N>
size_t strip_ending(const char* text, size_t count, size_t boundary, const Rule (&rules)[N]) {
    for (const auto& ending : rules) {
        if (count < boundary || ending.length > count - boundary) continue;
        const size_t start = count - ending.length;
        size_t i = 0;
        while (i < ending.length && letter(text, start + i) == ending.suffix[i]) ++i;
        if (i != ending.length) continue;
        if (ending.after_a_ya) {
            if (start == boundary) return count;
            const auto before = letter(text, start - 1);
            if (before != U'а' && before != U'я') return count;
        }
        return start;
    }
    return count;
}
}

size_t stem_token(const char* text, size_t bytes) {
    if (!bytes || bytes % 2) return bytes;
    const size_t letters = bytes / 2;
    size_t rv = letters;
    for (size_t i = 0; i < letters; ++i) {
        const auto c = letter(text, i);
        if (c < U'а' || c > U'я') return bytes;
        if (rv == letters && vowel(c)) rv = i + 1;
    }
    if (rv == letters) return bytes;
    const size_t r1 = region_after_vowel_and_consonant(text, 0, letters);
    const size_t r2 = region_after_vowel_and_consonant(text, r1, letters);

    // Step 1: gerund, or reflexive ending followed by one grammatical class.
    size_t size = strip_ending(text, letters, rv, gerund);
    if (size == letters) {
        size = strip_ending(text, size, rv, reflexive);
        const size_t shorter = strip_ending(text, size, rv, adjective);
        if (shorter != size) {
            size = strip_ending(text, shorter, rv, participle);
        } else {
            const size_t after_verb = strip_ending(text, size, rv, verb);
            size = after_verb != size ? after_verb : strip_ending(text, size, rv, noun);
        }
    }

    // Steps 2 and 3: residual и and derivational suffix in R2.
    if (size > rv && letter(text, size - 1) == U'и') --size;
    size = strip_ending(text, size, r2, derivational);

    // Step 4: superlative, double н or soft sign.
    size_t shorter = strip_ending(text, size, rv, superlative);
    if (shorter >= rv + 2 && letter(text, shorter - 1) == U'н' && letter(text, shorter - 2) == U'н')
        --shorter;
    else if (shorter == size && size > rv && letter(text, size - 1) == U'ь')
        --shorter;
    return shorter * 2;
}
}
