// lzma_enc.inc - self-contained LZMA1 encoder (hash-chain match finder, lazy parsing, rep0-3 matches).
// Output: raw LZMA stream with end-of-stream marker, .lzma "alone" files, or ZIP method-14 payloads.
// Params: lc=3 lp=0 pb=2. Include once into a translation unit; everything lives in namespace lzenc.
#ifndef LZMA_ENC_INC
#define LZMA_ENC_INC

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <string>
#include <vector>
#include <algorithm>
#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace lzenc {

namespace detail {
inline unsigned bsr32(uint32_t v) {  // index of highest set bit, v != 0
#if defined(_MSC_VER)
    unsigned long i; _BitScanReverse(&i, v); return (unsigned)i;
#else
    return 31u - (unsigned)__builtin_clz(v);
#endif
}
inline unsigned ctz64(uint64_t v) {  // v != 0
#if defined(_MSC_VER) && defined(_M_X64)
    unsigned long i; _BitScanForward64(&i, v); return (unsigned)i;
#elif defined(_MSC_VER)
    unsigned long i;
    if ((uint32_t)v) { _BitScanForward(&i, (uint32_t)v); return (unsigned)i; }
    _BitScanForward(&i, (uint32_t)(v >> 32)); return (unsigned)i + 32;
#else
    return (unsigned)__builtin_ctzll(v);
#endif
}
// Length of the common prefix of a and b, at most max bytes.
inline unsigned match_len(const uint8_t* a, const uint8_t* b, unsigned max) {
    unsigned l = 0;
    while (l + 8 <= max) {
        uint64_t x, y; memcpy(&x, a + l, 8); memcpy(&y, b + l, 8);
        x ^= y;
        if (x) return l + (ctz64(x) >> 3);
        l += 8;
    }
    while (l < max && a[l] == b[l]) l++;
    return l;
}
}  // namespace detail

struct Encoder {
    explicit Encoder(uint32_t dict_size = 1u << 23) { init(dict_size); }
    ~Encoder() {}

    // Append input; compressed bytes accumulate in out().
    void write(const void* data, size_t n) {
        const uint8_t* s = (const uint8_t*)data;
        while (n) {
            size_t space = cap_ - end_;
            if (!space) {
                process(false);
                compact();
                space = cap_ - end_;
                if (!space) return;  // cannot happen (cap_ >= dict_ + 4 MiB)
            }
            size_t k = n < space ? n : space;
            memcpy(&buf_[end_], s, k);
            end_ += k; s += k; n -= k;
            process(false);
        }
    }
    // Encode what is left, write the end-of-stream marker, flush the range coder.
    void finish() {
        if (finished_) return;
        process(true);
        // EOS marker = a match with distance 0xFFFFFFFF
        unsigned ps = (unsigned)total_ & 3;
        bit(is_match_[(state_ << 4) + ps], 1);
        bit(is_rep_[state_], 0);
        enc_len(len_, 2, ps);
        enc_dist(0xFFFFFFFFu, 2);
        for (int i = 0; i < 5; i++) shift_low();
        finished_ = true;
    }
    std::string& out() { return out_; }
    unsigned char props_byte() const { return (unsigned char)((kPb * 5 + kLp) * 9 + kLc); }
    uint32_t dict() const { return dict_; }

private:
    typedef uint16_t P;
    enum { kLc = 3, kLp = 0, kPb = 2, kMaxLen = 273, kNice = 273, kDepth = 128,
           kHashBits = 20, kLookahead = 300, kShortRep = 1 };

    struct LenEnc { P choice, choice2, low[4][8], mid[4][8], high[256]; };
    struct Found { unsigned rlen[4]; unsigned mlen, mdist; };

    // ---- state ----
    std::string out_;
    uint32_t dict_ = 0;
    bool finished_ = false;
    // range coder
    uint64_t low_ = 0; uint32_t range_ = 0xFFFFFFFFu; uint8_t cache_ = 0; uint64_t cache_size_ = 1;
    // models
    unsigned state_ = 0; uint32_t rep_[4] = {0, 0, 0, 0};
    P is_match_[12 << 4], is_rep_[12], g0_[12], g1_[12], g2_[12], rep0long_[12 << 4];
    P pos_slot_[4][64], pos_spec_[115], align_[16];
    std::vector<P> lit_;
    LenEnc len_, replen_;
    // window and match finder
    std::vector<uint8_t> buf_;
    std::vector<uint32_t> chain_, head4_, head3_;   // entries are pos+1, 0 = none
    size_t cap_ = 0, end_ = 0, pos_ = 0, hashed_ = 0;
    uint64_t total_ = 0;                            // bytes encoded so far (stream position)
    bool cvalid_ = false; size_t cpos_ = 0; Found cf_;

    template <class T> static void fill_probs(T& x) { P* p = (P*)&x; for (size_t i = 0; i < sizeof(T) / sizeof(P); i++) p[i] = 1024; }

    void init(uint32_t d) {
        // liblzma's FORMAT_AUTO only accepts 2^n or 2^n+2^(n-1) dictionary sizes
        if (d < 4096) d = 4096;
        if (d > 0x60000000u) d = 0x60000000u;
        uint32_t n = 4096;
        for (;;) {
            if (n >= d) break;
            if (n + (n >> 1) >= d) { n += n >> 1; break; }
            n <<= 1;
        }
        dict_ = n;
        fill_probs(is_match_); fill_probs(is_rep_); fill_probs(g0_); fill_probs(g1_); fill_probs(g2_);
        fill_probs(rep0long_); fill_probs(pos_slot_); fill_probs(pos_spec_); fill_probs(align_);
        fill_probs(len_); fill_probs(replen_);
        lit_.assign((size_t)0x300 << (kLc + kLp), 1024);
        cap_ = (size_t)dict_ + (4u << 20);
        buf_.assign(cap_ + 16, 0);
        chain_.assign(cap_, 0);
        head4_.assign((size_t)1 << kHashBits, 0);
        head3_.assign((size_t)1 << 16, 0);
        out_.reserve(1 << 16);
    }

    // ---- range coder ----
    void shift_low() {
        if ((uint32_t)low_ < 0xFF000000u || (low_ >> 32) != 0) {
            uint8_t t = cache_;
            do { out_.push_back((char)(uint8_t)(t + (uint8_t)(low_ >> 32))); t = 0xFF; } while (--cache_size_ != 0);
            cache_ = (uint8_t)(low_ >> 24);
        }
        cache_size_++;
        low_ = (low_ & 0x00FFFFFFu) << 8;
    }
    inline void bit(P& p, unsigned b) {
        uint32_t bound = (range_ >> 11) * p;
        if (!b) { range_ = bound; p = (P)(p + ((2048 - p) >> 5)); }
        else { low_ += bound; range_ -= bound; p = (P)(p - (p >> 5)); }
        while (range_ < (1u << 24)) { range_ <<= 8; shift_low(); }
    }
    void direct(uint32_t v, unsigned nbits) {
        while (nbits--) {
            range_ >>= 1;
            if ((v >> nbits) & 1) low_ += range_;
            while (range_ < (1u << 24)) { range_ <<= 8; shift_low(); }
        }
    }
    void tree(P* probs, unsigned bits, unsigned sym) {
        unsigned m = 1;
        while (bits--) { unsigned b = (sym >> bits) & 1; bit(probs[m], b); m = (m << 1) | b; }
    }
    void rtree(P* probs, unsigned bits, unsigned sym) {
        unsigned m = 1;
        while (bits--) { unsigned b = sym & 1; sym >>= 1; bit(probs[m], b); m = (m << 1) | b; }
    }

    // ---- symbol encoders ----
    void enc_len(LenEnc& e, unsigned len, unsigned ps) {
        len -= 2;
        if (len < 8) { bit(e.choice, 0); tree(e.low[ps], 3, len); }
        else if (len < 16) { bit(e.choice, 1); bit(e.choice2, 0); tree(e.mid[ps], 3, len - 8); }
        else { bit(e.choice, 1); bit(e.choice2, 1); tree(e.high, 8, len - 16); }
    }
    void enc_dist(uint32_t d, unsigned len) {   // d = distance - 1
        unsigned ls = len - 2 < 4 ? len - 2 : 3;
        unsigned slot;
        if (d < 4) slot = d;
        else { unsigned h = detail::bsr32(d); slot = (h << 1) | ((d >> (h - 1)) & 1); }
        tree(pos_slot_[ls], 6, slot);
        if (slot >= 4) {
            unsigned fb = (slot >> 1) - 1;
            uint32_t base = (2u | (slot & 1)) << fb;
            uint32_t red = d - base;
            if (slot < 14) rtree(pos_spec_ + base - slot - 1, fb, red);
            else { direct(red >> 4, fb - 4); rtree(align_, 4, red & 15); }
        }
    }
    void st_lit() { state_ = state_ < 4 ? 0 : state_ < 10 ? state_ - 3 : state_ - 6; }

    void emit_literal(size_t p) {
        unsigned ps = (unsigned)total_ & 3;
        bit(is_match_[(state_ << 4) + ps], 0);
        unsigned prev = p ? buf_[p - 1] : 0;
        P* probs = &lit_[(size_t)0x300 * (prev >> (8 - kLc))];
        unsigned sym = buf_[p] | 0x100;
        if (state_ < 7) {
            do { bit(probs[sym >> 8], (sym >> 7) & 1); sym <<= 1; } while (sym < 0x10000);
        } else {   // matched literal: the byte at rep0 steers the contexts
            unsigned mb = buf_[p - rep_[0] - 1], offs = 0x100;
            do {
                mb <<= 1;
                bit(probs[offs + (mb & offs) + (sym >> 8)], (sym >> 7) & 1);
                sym <<= 1;
                offs &= ~(mb ^ sym);
            } while (sym < 0x10000);
        }
        st_lit();
        pos_++; total_++;
    }
    void emit_shortrep() {
        unsigned ps = (unsigned)total_ & 3;
        bit(is_match_[(state_ << 4) + ps], 1);
        bit(is_rep_[state_], 1);
        bit(g0_[state_], 0);
        bit(rep0long_[(state_ << 4) + ps], 0);
        state_ = state_ < 7 ? 9 : 11;
        pos_++; total_++;
    }
    void emit_match(unsigned len, uint32_t dist) {   // dist is 1-based
        unsigned ps = (unsigned)total_ & 3;
        bit(is_match_[(state_ << 4) + ps], 1);
        bit(is_rep_[state_], 0);
        enc_len(len_, len, ps);
        enc_dist(dist - 1, len);
        rep_[3] = rep_[2]; rep_[2] = rep_[1]; rep_[1] = rep_[0]; rep_[0] = dist - 1;
        state_ = state_ < 7 ? 7 : 10;
        pos_ += len; total_ += len;
    }
    void emit_rep(unsigned idx, unsigned len) {
        unsigned ps = (unsigned)total_ & 3;
        bit(is_match_[(state_ << 4) + ps], 1);
        bit(is_rep_[state_], 1);
        if (idx == 0) {
            bit(g0_[state_], 0);
            bit(rep0long_[(state_ << 4) + ps], 1);
        } else {
            bit(g0_[state_], 1);
            if (idx == 1) bit(g1_[state_], 0);
            else { bit(g1_[state_], 1); bit(g2_[state_], idx - 2); }
            uint32_t d = rep_[idx];
            for (unsigned i = idx; i > 0; i--) rep_[i] = rep_[i - 1];
            rep_[0] = d;
        }
        enc_len(replen_, len, ps);
        state_ = state_ < 7 ? 8 : 11;
        pos_ += len; total_ += len;
    }

    // ---- match finder ----
    inline uint32_t h4(size_t p) const {
        uint32_t v; memcpy(&v, &buf_[p], 4);
        return (v * 2654435761u) >> (32 - kHashBits);
    }
    inline uint32_t h3(size_t p) const {
        uint32_t v = buf_[p] | (buf_[p + 1] << 8) | (buf_[p + 2] << 16);
        return (v * 2654435761u) >> 16;
    }
    void insert(size_t p) {
        size_t left = end_ - p;
        if (left >= 4) { uint32_t h = h4(p); chain_[p] = head4_[h]; head4_[h] = (uint32_t)p + 1; }
        if (left >= 3) head3_[h3(p)] = (uint32_t)p + 1;
    }
    void insert_upto(size_t q) { while (hashed_ < q) insert(hashed_++); }

    Found find(size_t p) {
        Found f; f.mlen = 0; f.mdist = 0;
        insert_upto(p);
        unsigned avail = (unsigned)std::min<size_t>(end_ - p, kMaxLen);
        const uint8_t* cur = &buf_[p];
        for (int i = 0; i < 4; i++) {
            size_t d = (size_t)rep_[i] + 1;
            f.rlen[i] = (d <= p && d <= dict_ && avail >= 2) ? detail::match_len(cur, cur - d, avail) : 0;
        }
        if (avail >= 3) {
            unsigned nice = avail < kNice ? avail : kNice;
            unsigned best = 1; size_t bestd = 0;
            if (avail >= 4) {
                uint32_t v = head4_[h4(p)];
                for (int depth = kDepth; v && depth; depth--) {
                    size_t cp = v - 1, d = p - cp;
                    if (d > dict_) break;
                    if (buf_[cp + best] == cur[best]) {
                        unsigned l = detail::match_len(cur, &buf_[cp], avail);
                        if (l > best) { best = l; bestd = d; if (l >= nice) break; }
                    }
                    v = chain_[cp];
                }
            }
            if (best < 3) {   // short matches via the 3-byte table, only if close
                uint32_t v = head3_[h3(p)];
                if (v) {
                    size_t cp = v - 1, d = p - cp;
                    if (d <= (1u << 14) && d <= dict_) {
                        unsigned l = detail::match_len(cur, &buf_[cp], avail);
                        if (l >= 3 && l > best) { best = l; bestd = d; }
                    }
                }
            }
            if (best >= 3) { f.mlen = best; f.mdist = (unsigned)bestd; }
        }
        if (hashed_ == p) { insert(p); hashed_ = p + 1; }
        return f;
    }

    // ---- parser ----
    static bool change_pair(uint32_t sm, uint32_t big) { return (big >> 7) > sm; }

    void step() {
        size_t p = pos_;
        unsigned avail = (unsigned)std::min<size_t>(end_ - p, kMaxLen);
        Found f;
        if (cvalid_ && cpos_ == p) f = cf_; else f = find(p);
        cvalid_ = false;
        unsigned rl = 0, ri = 0;
        for (unsigned i = 0; i < 4; i++) if (f.rlen[i] > rl) { rl = f.rlen[i]; ri = i; }
        unsigned ml = f.mlen, md = f.mdist;
        unsigned nice = avail < kNice ? avail : kNice;

        if (avail >= 2) {
            if (rl >= nice) { do_rep(p, ri, rl); return; }
            if (ml >= nice) { do_match(p, ml, md); return; }
            if (rl >= 2 && (rl + 1 >= ml || (rl + 2 >= ml && md >= (1u << 9)) || (rl + 3 >= ml && md >= (1u << 15)))) {
                do_rep(p, ri, rl); return;
            }
            if (ml >= 2 && avail > 2) {
                // lazy check: is a better match one byte further?
                if (end_ - (p + 1) >= 2) {
                    Found n = find(p + 1);
                    cf_ = n; cpos_ = p + 1; cvalid_ = true;
                    unsigned lim = ml - 1 > 2 ? ml - 1 : 2;
                    bool later = false;
                    for (int i = 0; i < 4; i++) if (n.rlen[i] >= lim) later = true;
                    unsigned nl = n.mlen, nd = n.mdist;
                    if ((nl >= ml && nd < md) || (nl == ml + 1 && !change_pair(md, nd)) || (nl > ml + 1) ||
                        (nl + 1 >= ml && ml >= 3 && change_pair(nd, md)))
                        later = true;
                    if (!later) { cvalid_ = false; do_match(p, ml, md); return; }
                } else { do_match(p, ml, md); return; }
            }
        }
        // literal (or a one-byte rep0 match)
        if (kShortRep && total_ > 0 && (size_t)rep_[0] + 1 <= p && (size_t)rep_[0] < dict_ &&
            buf_[p] == buf_[p - rep_[0] - 1] && state_ >= 7)
            emit_shortrep();
        else
            emit_literal(p);
    }
    void do_rep(size_t p, unsigned idx, unsigned len) { (void)p; emit_rep(idx, len); }
    void do_match(size_t p, unsigned len, unsigned dist) { (void)p; emit_match(len, dist); }

    void process(bool fin) {
        if (fin) { while (pos_ < end_) step(); }
        else { while (end_ - pos_ >= kLookahead) step(); }
    }

    // Slide the window: drop everything older than dict_ bytes before pos_.
    void compact() {
        if (pos_ <= dict_) return;
        size_t S = (pos_ - dict_) & ~(size_t)15;   // multiple of 16 keeps posState parity
        if (!S) return;
        memmove(&buf_[0], &buf_[S], end_ - S);
        memmove(&chain_[0], &chain_[S], (end_ - S) * sizeof(uint32_t));
        uint32_t s32 = (uint32_t)S;
        for (size_t i = 0; i < end_ - S; i++) { uint32_t v = chain_[i]; chain_[i] = v > s32 ? v - s32 : 0; }
        for (size_t i = 0; i < head4_.size(); i++) { uint32_t v = head4_[i]; head4_[i] = v > s32 ? v - s32 : 0; }
        for (size_t i = 0; i < head3_.size(); i++) { uint32_t v = head3_[i]; head3_[i] = v > s32 ? v - s32 : 0; }
        pos_ -= S; end_ -= S;
        hashed_ = hashed_ >= S ? hashed_ - S : 0;
        if (cvalid_) cpos_ -= S;
    }
};

// .lzma "alone" file: props byte + dict LE32 + 8-byte unknown size (all FF) + stream with EOS marker.
inline std::string alone(const std::string& data) {
    Encoder e;
    std::string r;
    r.push_back((char)e.props_byte());
    uint32_t d = e.dict();
    for (int i = 0; i < 4; i++) r.push_back((char)(d >> (8 * i)));
    for (int i = 0; i < 8; i++) r.push_back((char)0xFF);
    e.write(data.data(), data.size());
    e.finish();
    r += e.out();
    return r;
}

// ZIP method 14 payload: LZMA SDK version 9.20, props size 5, props, raw stream with EOS marker.
inline std::string zip_payload(const std::string& data) {
    Encoder e;
    std::string r;
    r.push_back(9); r.push_back(20); r.push_back(5); r.push_back(0);
    r.push_back((char)e.props_byte());
    uint32_t d = e.dict();
    for (int i = 0; i < 4; i++) r.push_back((char)(d >> (8 * i)));
    e.write(data.data(), data.size());
    e.finish();
    r += e.out();
    return r;
}

}  // namespace lzenc

#endif  // LZMA_ENC_INC
