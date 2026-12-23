#include "compressed_index.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <utility>

#include "dictionary_codec.h"

namespace lab11 {
namespace {

uint32_t get_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t get_u64(const uint8_t* p) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) value |= static_cast<uint64_t>(p[i]) << (8 * i);
    return value;
}

double get_f64(const uint8_t* p) {
    const uint64_t bits = get_u64(p);
    double value = 0.0;
    static_assert(sizeof(bits) == sizeof(value), "unexpected double size");
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool checked_end(uint64_t offset, uint64_t length, uint64_t limit) {
    return offset <= limit && length <= limit - offset;
}

bool read_file(const std::string& path, std::vector<uint8_t>& out, std::string& error) {
    const std::filesystem::path native = std::filesystem::u8path(path);
    std::ifstream input(native, std::ios::binary | std::ios::ate);
    if (!input) {
        error = "cannot open index";
        return false;
    }
    const std::streamoff size = input.tellg();
    if (size < 0) {
        error = "cannot size index";
        return false;
    }
    out.resize(static_cast<size_t>(size));
    input.seekg(0);
    if (size > 0) {
        input.read(reinterpret_cast<char*>(out.data()), size);
    }
    if (!input) {
        error = "cannot read index";
        return false;
    }
    return true;
}

struct Cursor {
    const uint8_t* data;
    size_t size;
    size_t pos = 0;
    bool ok = true;

    bool need(size_t n) {
        if (!ok || n > size - pos) {
            ok = false;
            return false;
        }
        return true;
    }
    uint32_t u32() {
        if (!need(4)) return 0;
        const uint32_t value = get_u32(data + pos);
        pos += 4;
        return value;
    }
    uint64_t u64() {
        if (!need(8)) return 0;
        const uint64_t value = get_u64(data + pos);
        pos += 8;
        return value;
    }
    double f64() {
        if (!need(8)) return 0.0;
        const double value = get_f64(data + pos);
        pos += 8;
        return value;
    }
    std::string str() {
        const uint32_t length = u32();
        if (!ok || !need(length)) {
            ok = false;
            return {};
        }
        std::string value(reinterpret_cast<const char*>(data + pos), length);
        pos += length;
        return value;
    }
};

}  // namespace

bool CompressedIndex::load(const std::string& path, std::string& error) {
    bytes_.clear();
    docs_.clear();
    terms_.clear();
    term_doc_bytes_.clear();
    term_tf_bytes_.clear();
    lookup_.reset();
    codec_ = Codec::None;
    flags_ = 0;
    header_bytes_ = 0;
    dictionary_block_size_ = 0;
    total_tokens_ = 0;
    total_postings_ = 0;
    average_doc_length_ = 0.0;
    docs_offset_ = term_arena_offset_ = terms_offset_ = postings_offset_ = 0;
    dictionary_strings_bytes_ = dictionary_table_bytes_ = 0;
    error.clear();

    if (!read_file(path, bytes_, error)) return false;
    const uint8_t* data = bytes_.data();
    const uint64_t size = bytes_.size();
    if (size < labv2::kHeaderBytes) {
        error = "index too small";
        return false;
    }

    const uint32_t magic = get_u32(data);
    const uint32_t version = get_u32(data + 4);
    header_bytes_ = get_u32(data + 8);
    flags_ = get_u32(data + 12);
    if (magic != labv2::kIndexMagic) {
        error = "bad index magic";
        return false;
    }
    if (version != labv2::kIndexVersion) {
        error = "unsupported index version";
        return false;
    }
    if (header_bytes_ < labv2::kHeaderBytes || header_bytes_ > size) {
        error = "bad header size";
        return false;
    }
    const uint32_t allowed_flags = labv2::kFlagStemming | kCodecMask;
    if ((flags_ & ~allowed_flags) != 0) {
        error = "unsupported header flags";
        return false;
    }
    codec_ = codec_from_flags(flags_);
    if (static_cast<uint32_t>(codec_) > static_cast<uint32_t>(Codec::Simple9)) {
        error = "unknown posting codec";
        return false;
    }

    const uint32_t doc_count = get_u32(data + 16);
    const uint32_t term_count = get_u32(data + 20);
    total_tokens_ = get_u64(data + 24);
    total_postings_ = get_u64(data + 32);
    average_doc_length_ = get_f64(data + 40);
    docs_offset_ = get_u64(data + 48);
    term_arena_offset_ = get_u64(data + 56);
    terms_offset_ = get_u64(data + 64);
    postings_offset_ = get_u64(data + 72);
    const uint64_t declared_bytes = get_u64(data + 80);

    if (declared_bytes != size) {
        error = "index size mismatch";
        return false;
    }
    if (docs_offset_ != header_bytes_ || term_arena_offset_ < docs_offset_ ||
        terms_offset_ < term_arena_offset_ || postings_offset_ < terms_offset_ ||
        postings_offset_ > size) {
        error = "bad section offsets";
        return false;
    }
    if (term_arena_offset_ > size || terms_offset_ > size) {
        error = "section offset out of range";
        return false;
    }

    Cursor docs{data, static_cast<size_t>(term_arena_offset_), static_cast<size_t>(docs_offset_)};
    docs_.reserve(doc_count);
    for (uint32_t i = 0; i < doc_count; ++i) {
        labv2::DocInfo doc;
        doc.id = docs.str();
        doc.title = docs.str();
        doc.url = docs.str();
        doc.length = docs.u32();
        doc.norm = docs.f64();
        if (!docs.ok || !std::isfinite(doc.norm) || doc.norm < 0.0) {
            error = "truncated documents";
            return false;
        }
        docs_.push_back(std::move(doc));
    }
    if (docs.pos != term_arena_offset_) {
        error = "document section size mismatch";
        return false;
    }

    uint64_t df_sum = 0;
    terms_.reserve(term_count);
    lookup_.reset(new lab::Terms());

    if (codec_ == Codec::None) {
        const uint64_t arena_bytes = terms_offset_ - term_arena_offset_;
        const uint64_t table_bytes = static_cast<uint64_t>(term_count) * labv2::kDictionaryEntryBytes;
        if (!checked_end(terms_offset_, table_bytes, postings_offset_) ||
            terms_offset_ + table_bytes != postings_offset_) {
            error = "bad dictionary bounds";
            return false;
        }
        Cursor dict{data, static_cast<size_t>(postings_offset_), static_cast<size_t>(terms_offset_)};
        for (uint32_t i = 0; i < term_count; ++i) {
            labv2::TermInfo term;
            const uint32_t arena_relative = dict.u32();
            const uint32_t text_bytes = dict.u32();
            term.df = dict.u32();
            const uint32_t reserved = dict.u32();
            term.postings_offset = dict.u64();
            if (!dict.ok || reserved != 0 || !checked_end(arena_relative, text_bytes, arena_bytes) ||
                term.df > doc_count) {
                error = "bad dictionary entry";
                return false;
            }
            const uint64_t post_bytes = static_cast<uint64_t>(term.df) * 8ull;
            if (term.postings_offset < postings_offset_ ||
                !checked_end(term.postings_offset, post_bytes, size)) {
                error = "bad posting offset";
                return false;
            }
            term.text.assign(
                reinterpret_cast<const char*>(data + term_arena_offset_ + arena_relative),
                text_bytes);
            term_doc_bytes_.push_back(term.df * 4u);
            term_tf_bytes_.push_back(term.df * 4u);
            df_sum += term.df;
            const uint32_t lookup_id = lookup_->intern(term.text.data(), term.text.size());
            if (lookup_id != i + 1) {
                error = "duplicate term in dictionary";
                return false;
            }
            terms_.push_back(std::move(term));
        }
        if (dict.pos != postings_offset_) {
            error = "dictionary size mismatch";
            return false;
        }
        dictionary_strings_bytes_ = arena_bytes;
        dictionary_table_bytes_ = table_bytes;
        dictionary_block_size_ = 0;
    } else {
        if (term_arena_offset_ != terms_offset_) {
            error = "compressed index must not have a term arena";
            return false;
        }
        std::vector<std::string> texts;
        std::vector<uint32_t> df;
        std::vector<uint32_t> doc_bytes;
        std::vector<uint32_t> tf_bytes;
        std::vector<uint64_t> offsets;
        uint64_t strings_bytes = 0;
        if (!decode_dictionary(data + terms_offset_,
                               static_cast<size_t>(postings_offset_ - terms_offset_), texts,
                               df, doc_bytes, tf_bytes, offsets, dictionary_block_size_,
                               strings_bytes, error)) {
            return false;
        }
        if (texts.size() != term_count) {
            error = "dictionary term count mismatch";
            return false;
        }
        dictionary_strings_bytes_ = strings_bytes;
        dictionary_table_bytes_ = static_cast<uint64_t>(term_count) * kDictionaryEntryBytes;
        for (uint32_t i = 0; i < term_count; ++i) {
            labv2::TermInfo term;
            term.text = std::move(texts[i]);
            term.df = df[i];
            term.postings_offset = offsets[i];
            if (term.df > doc_count) {
                error = "dictionary df exceeds document count";
                return false;
            }
            if ((term.df == 0 && (doc_bytes[i] != 0 || tf_bytes[i] != 0)) ||
                (term.df != 0 && (doc_bytes[i] == 0 || tf_bytes[i] == 0))) {
                error = "bad compressed posting stream size";
                return false;
            }
            const uint64_t bytes = static_cast<uint64_t>(doc_bytes[i]) + tf_bytes[i];
            if (term.postings_offset < postings_offset_ ||
                !checked_end(term.postings_offset, bytes, size)) {
                error = "bad compressed posting offset";
                return false;
            }
            term_doc_bytes_.push_back(doc_bytes[i]);
            term_tf_bytes_.push_back(tf_bytes[i]);
            df_sum += term.df;
            const uint32_t lookup_id = lookup_->intern(term.text.data(), term.text.size());
            if (lookup_id != i + 1) {
                error = "duplicate term in dictionary";
                return false;
            }
            terms_.push_back(std::move(term));
        }
    }

    if (df_sum != total_postings_) {
        error = "dictionary/postings count mismatch";
        return false;
    }
    return true;
}

const labv2::DocInfo& CompressedIndex::document(uint32_t doc_id) const {
    if (doc_id >= docs_.size()) throw "document id out of range";
    return docs_[doc_id];
}

bool CompressedIndex::find_term(const std::string& text, uint32_t& term_id) const {
    if (!lookup_) return false;
    const uint32_t id = lookup_->find(text.data(), text.size());
    if (id == 0) return false;
    term_id = id - 1;
    return true;
}

uint32_t CompressedIndex::term_df(uint32_t term_id) const {
    if (term_id >= terms_.size()) throw "term id out of range";
    return terms_[term_id].df;
}

const std::string& CompressedIndex::term_text(uint32_t term_id) const {
    if (term_id >= terms_.size()) throw "term id out of range";
    return terms_[term_id].text;
}

double CompressedIndex::idf(uint32_t term_id) const {
    const uint32_t df = term_df(term_id);
    if (!df || !doc_count()) return 0.0;
    return std::log2(static_cast<double>(doc_count()) / static_cast<double>(df));
}

uint32_t CompressedIndex::posting_bytes(uint32_t term_id) const {
    return term_doc_bytes(term_id) + term_tf_bytes(term_id);
}

uint32_t CompressedIndex::term_doc_bytes(uint32_t term_id) const {
    if (term_id >= term_doc_bytes_.size()) throw "term id out of range";
    return term_doc_bytes_[term_id];
}

uint32_t CompressedIndex::term_tf_bytes(uint32_t term_id) const {
    if (term_id >= term_tf_bytes_.size()) throw "term id out of range";
    return term_tf_bytes_[term_id];
}

CompressedIndex::SectionSizes CompressedIndex::sections() const {
    SectionSizes sizes;
    sizes.header = header_bytes_;
    sizes.documents = term_arena_offset_ - docs_offset_;
    sizes.dictionary = postings_offset_ - term_arena_offset_;
    sizes.postings = bytes_.size() - postings_offset_;
    sizes.total = bytes_.size();
    return sizes;
}

void CompressedIndex::postings(uint32_t term_id, std::vector<labv2::Posting>& out) const {
    std::string error;
    if (!postings(term_id, out, error)) throw error.c_str();
}

bool CompressedIndex::postings(uint32_t term_id, std::vector<labv2::Posting>& out,
                               std::string& error) const {
    out.clear();
    error.clear();
    if (term_id >= terms_.size()) {
        error = "term id out of range";
        return false;
    }
    const labv2::TermInfo& term = terms_[term_id];
    const uint32_t doc_bytes = term_doc_bytes_[term_id];
    const uint32_t tf_bytes = term_tf_bytes_[term_id];
    out.reserve(term.df);

    if (codec_ == Codec::None) {
        const uint8_t* base = bytes_.data() + term.postings_offset;
        uint64_t previous = 0;
        for (uint32_t i = 0; i < term.df; ++i) {
            const uint32_t delta = get_u32(base + 8ull * i);
            const uint32_t tf = get_u32(base + 8ull * i + 4);
            if (i > 0 && delta == 0) {
                error = "raw postings are not strictly ordered";
                out.clear();
                return false;
            }
            const uint64_t doc = previous + delta;
            if (doc >= doc_count() || tf == 0) {
                error = "invalid raw posting";
                out.clear();
                return false;
            }
            out.push_back({static_cast<uint32_t>(doc), tf});
            previous = doc;
        }
        return true;
    }

    std::vector<uint32_t> deltas;
    std::vector<uint32_t> tfs;
    size_t consumed = 0;
    const uint8_t* base = bytes_.data() + term.postings_offset;
    if (!decode_values(codec_, base, doc_bytes, term.df, deltas, consumed, error)) {
        return false;
    }
    if (consumed != doc_bytes) {
        error = "compressed doc-delta stream size mismatch";
        return false;
    }
    if (!decode_values(codec_, base + doc_bytes, tf_bytes, term.df, tfs, consumed, error)) {
        return false;
    }
    if (consumed != tf_bytes) {
        error = "compressed tf stream size mismatch";
        return false;
    }
    uint64_t previous = 0;
    for (uint32_t i = 0; i < term.df; ++i) {
        const uint32_t delta = deltas[i];
        const uint32_t tf = tfs[i];
        if (i > 0 && delta == 0) {
            error = "compressed postings are not strictly ordered";
            out.clear();
            return false;
        }
        const uint64_t doc = previous + delta;
        if (doc >= doc_count() || tf == 0) {
            error = "invalid compressed posting";
            out.clear();
            return false;
        }
        out.push_back({static_cast<uint32_t>(doc), tf});
        previous = doc;
    }
    return true;
}

}  // namespace lab11
