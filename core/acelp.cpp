// TETRA ACELP speech decoder, EN 300 395-2 clause 5 (decoder) with its normative fixed-point arithmetic.
#include "acelp.h"
#include <cstring>

#ifdef TETRA_NO_ACELP
// Audio-free build (-DTETRA_NO_ACELP): the ETSI ACELP tables are not present, so every speech
// frame decodes to silence. The protocol/control/DMO/TMO decoder is unaffected.
namespace tetra {

    void AcelpDecoder::reset() {
        memset(oldExc, 0, sizeof(oldExc));
        memset(lspOld, 0, sizeof(lspOld));
        memset(lspNew, 0, sizeof(lspNew));
        memset(memSyn, 0, sizeof(memSyn));
        memset(oldParm, 0, sizeof(oldParm));
        oldT0 = lastEnerPit = lastEnerCod = 0;
        memset(fGamma3, 0, sizeof(fGamma3));
        memset(fGamma4, 0, sizeof(fGamma4));
    }

    void AcelpDecoder::decode(const uint8_t*, bool, int16_t* pcm240) {
        memset(pcm240, 0, L_FRAME * sizeof(int16_t));
    }

}
#else
#include "acelp_tables.h"

namespace tetra {

    // ---- Saturating 16/32-bit fixed-point primitives (ITU-T/ETSI basic operator semantics) ----
    namespace {

        constexpr int32_t MAX32 = 0x7fffffff;
        constexpr int32_t MIN32 = (int32_t)0x80000000;

        inline int16_t sat16(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v; }
        inline int32_t sat32(int64_t v) { return v > MAX32 ? MAX32 : v < MIN32 ? MIN32 : (int32_t)v; }

        inline int16_t add(int16_t a, int16_t b) { return sat16((int32_t)a + b); }
        inline int16_t sub(int16_t a, int16_t b) { return sat16((int32_t)a - b); }
        inline int16_t mult(int16_t a, int16_t b) { return sat16(((int32_t)a * b) >> 15); }
        inline int32_t L_mult(int16_t a, int16_t b) {
            int32_t p = (int32_t)a * b;
            return p != 0x40000000 ? p * 2 : MAX32;
        }
        inline int32_t L_mult0(int16_t a, int16_t b) { return (int32_t)a * b; }
        inline int32_t L_add(int32_t a, int32_t b) { return sat32((int64_t)a + b); }
        inline int32_t L_sub(int32_t a, int32_t b) { return sat32((int64_t)a - b); }
        inline int32_t L_mac(int32_t acc, int16_t a, int16_t b) { return L_add(acc, L_mult(a, b)); }
        inline int32_t L_msu(int32_t acc, int16_t a, int16_t b) { return L_sub(acc, L_mult(a, b)); }
        inline int32_t L_mac0(int32_t acc, int16_t a, int16_t b) { return L_add(acc, L_mult0(a, b)); }
        inline int32_t L_msu0(int32_t acc, int16_t a, int16_t b) { return L_sub(acc, L_mult0(a, b)); }
        inline int32_t L_negate(int32_t a) { return a == MIN32 ? MAX32 : -a; }
        inline int16_t extract_h(int32_t a) { return (int16_t)(a >> 16); }
        inline int16_t extract_l(int32_t a) { return (int16_t)a; }
        inline int32_t L_deposit_h(int16_t a) { return (int32_t)((uint32_t)(int32_t)a << 16); }
        inline int16_t roundL(int32_t a) { return extract_h(L_add(a, 0x8000)); }

        int32_t L_shr(int32_t a, int n);
        inline int32_t L_shl(int32_t a, int n) {
            if (n <= 0) { return L_shr(a, -n); }
            if (a == 0) { return 0; }
            if (n >= 31) { return a > 0 ? MAX32 : MIN32; }
            return sat32((int64_t)a << n);
        }
        int32_t L_shr(int32_t a, int n) {
            if (n < 0) { return L_shl(a, -n); }
            if (n >= 31) { return a < 0 ? -1 : 0; }
            return a >> n;
        }
        inline int32_t L_shr_r(int32_t a, int n) {
            if (n > 31) { return 0; }
            int32_t r = L_shr(a, n);
            if (n > 0 && (a & ((int32_t)1 << (n - 1)))) { r++; }
            return r;
        }
        int16_t shr(int16_t a, int n);
        inline int16_t shl(int16_t a, int n) {
            if (n < 0) { return shr(a, -n); }
            if (n > 15) { return a == 0 ? 0 : (a > 0 ? 32767 : -32768); }
            int32_t r = (int32_t)a * (1 << n);
            return r != (int16_t)r ? (a > 0 ? 32767 : -32768) : (int16_t)r;
        }
        int16_t shr(int16_t a, int n) {
            if (n < 0) { return shl(a, -n); }
            if (n >= 15) { return a < 0 ? -1 : 0; }
            return (int16_t)(a >> n);
        }
        inline int norm_l(int32_t a) {
            if (a == 0) { return 0; }
            if (a == -1) { return 31; }
            if (a < 0) { a = ~a; }
            int n = 0;
            while (a < 0x40000000) {
                a <<= 1;
                n++;
            }
            return n;
        }

        // TETRA extensions: shifted loads/adds expressed through multiply-accumulate, as in the standard
        inline int16_t pow2neg(int s) { return s == 15 ? (int16_t)-32768 : (int16_t)-(1 << s); }
        inline int32_t Load_sh(int16_t v, int s) { return L_msu0(0, v, pow2neg(s)); }
        inline int32_t Load_sh16(int16_t v) { return L_msu(0, v, -32768); }
        inline int32_t add_sh(int32_t acc, int16_t v, int s) { return L_msu0(acc, v, pow2neg(s)); }
        inline int32_t sub_sh(int32_t acc, int16_t v, int s) { return L_mac0(acc, v, pow2neg(s)); }
        inline int32_t sub_sh16(int32_t acc, int16_t v) { return L_mac(acc, v, -32768); }
        inline int16_t store_hi(int32_t a, int s) { return extract_l(L_shr(a, 16 - s)); }
        inline void L_extract(int32_t a, int16_t& hi, int16_t& lo) {
            hi = extract_h(L_shl(a, 1));
            lo = extract_l(sub_sh(a, hi, 15));
        }
        inline int32_t mpy_mix(int16_t hi, int16_t lo, int16_t n) {
            int16_t p1 = extract_h(L_mult0(lo, n));
            return add_sh(L_mult0(hi, n), p1, 1);
        }

        void log2fx(int32_t x, int16_t& exponent, int16_t& fraction) {
            if (x <= 0) {
                exponent = fraction = 0;
                return;
            }
            int e = norm_l(x);
            x = L_shl(x, e);
            exponent = sub(30, (int16_t)e);
            x = L_shr(x, 9);
            int16_t i = extract_h(x);
            x = L_shr(x, 1);
            int16_t a = (int16_t)(extract_l(x) & 0x7fff);
            i = sub(i, 32);
            int32_t y = L_deposit_h(acelp::TAB_LOG2[i]);
            int16_t t = sub(acelp::TAB_LOG2[i], acelp::TAB_LOG2[i + 1]);
            y = L_msu(y, t, a);
            fraction = extract_h(y);
        }

        int32_t pow2fx(int16_t exponent, int16_t fraction) {
            int32_t x = L_shl((int32_t)fraction, 6);
            int16_t i = extract_h(x);
            x = L_shr(x, 1);
            int16_t a = (int16_t)(extract_l(x) & 0x7fff);
            x = L_deposit_h(acelp::TAB_POW2[i]);
            int16_t t = sub(acelp::TAB_POW2[i], acelp::TAB_POW2[i + 1]);
            x = L_msu(x, t, a);
            return L_shr_r(x, sub(30, exponent));
        }

        // ---- LPC helpers ----

        constexpr int P = 10;

        // Sum and difference polynomials of the LSPs (cosine domain, Q15), result in Q24
        void lspPolynomial(const int16_t* lsp, int32_t* f) {
            f[0] = Load_sh(4096, 12);
            f[1] = sub_sh(0, lsp[0], 10);
            for (int i = 2; i <= 5; i++) {
                int16_t c = lsp[2 * (i - 1)];
                int p = i;
                f[p] = f[p - 2];
                for (int j = 1; j < i; j++, p--) {
                    int16_t hi, lo;
                    L_extract(f[p - 1], hi, lo);
                    int32_t t = L_shl(mpy_mix(hi, lo, c), 1);
                    f[p] = L_add(f[p], f[p - 2]);
                    f[p] = L_sub(f[p], t);
                }
                f[p] = sub_sh(f[p], c, 10);
            }
        }

        // LSP (Q15) to LPC coefficients a[0..10] (Q12)
        void lspToLpc(const int16_t* lsp, int16_t* a) {
            int32_t f1[6], f2[6];
            lspPolynomial(lsp, f1);
            lspPolynomial(lsp + 1, f2);
            for (int i = 5; i > 0; i--) {
                f1[i] = L_add(f1[i], f1[i - 1]);
                f2[i] = L_sub(f2[i], f2[i - 1]);
            }
            a[0] = 4096;
            for (int i = 1, j = 10; i <= 5; i++, j--) {
                a[i] = extract_l(L_shr_r(L_add(f1[i], f2[i]), 13));
                a[j] = extract_l(L_shr_r(L_sub(f1[i], f2[i]), 13));
            }
        }

        // LSP interpolation for the 4 subframes: 3/4 old + 1/4 new, 1/2 + 1/2, 1/4 + 3/4, new
        void interpolateLpc(const int16_t* lspOld, const int16_t* lspNew, int16_t* a) {
            int16_t facNew = 8192, facOld = 24576;
            int16_t lsp[P];
            for (int j = 0; j < 33; j += 11) {
                for (int i = 0; i < P; i++) {
                    lsp[i] = extract_h(L_mac(L_mult(lspOld[i], facOld), lspNew[i], facNew));
                }
                lspToLpc(lsp, &a[j]);
                facOld = sub(facOld, 8192);
                facNew = add(facNew, 8192);
            }
            lspToLpc(lspNew, &a[33]);
        }

        void weightFactors(int16_t gamma, int16_t* fac) {
            fac[0] = gamma;
            for (int i = 1; i < P; i++) { fac[i] = roundL(L_mult(fac[i - 1], gamma)); }
        }

        void weightLpc(const int16_t* a, const int16_t* fac, int16_t* out) {
            out[0] = a[0];
            for (int i = 1; i <= P; i++) { out[i] = roundL(L_mult(a[i], fac[i - 1])); }
        }

        // 1/A(z) synthesis; a[] in Q12. mem holds the last P outputs, updated if 'update'.
        void synthesis(const int16_t* a, const int16_t* x, int16_t* y, int lg, int16_t* mem, bool update) {
            int16_t tmp[80];
            int16_t* yy = tmp + P;
            memcpy(tmp, mem, P * sizeof(int16_t));
            for (int i = 0; i < lg; i++) {
                int32_t s = Load_sh(x[i], 12);
                for (int j = 1; j <= P; j++) { s = L_msu0(s, a[j], yy[i - j]); }
                s = add_sh(s, 1, 11);
                yy[i] = extract_h(L_shl(s, 4));
            }
            memcpy(y, yy, lg * sizeof(int16_t));
            if (update) { memcpy(mem, y + lg - P, P * sizeof(int16_t)); }
        }

        // Energy of the first 60 samples of the impulse response of 1/A(z)
        int32_t lpcGain(const int16_t* a) {
            int16_t h[60] = { 0 };
            int16_t mem[P] = { 0 };
            h[0] = 1024;
            synthesis(a, h, h, 60, mem, false);
            int32_t e = 0;
            for (int i = 0; i < 60; i++) { e = L_mac0(e, h[i], h[i]); }
            return e;
        }

        // Adaptive codebook: past excitation at fractional delay T0 + frac/3
        void pitchPredict(int16_t* exc, int t0, int frac, int len) {
            for (int i = 0; i < len; i++) {
                const int16_t* x = &exc[i - t0];
                if (frac == 0) {
                    exc[i] = x[0];
                    continue;
                }
                int32_t s = 0;
                for (int k = 0; k < 32; k++) {
                    s = frac > 0 ? L_mac0(s, x[k - 16], acelp::INTER32[k]) : L_mac0(s, x[k - 15], acelp::INTER32[31 - k]);
                }
                exc[i] = roundL(L_add(s, s));
            }
        }

        // Algebraic codebook: 4 signed pulses (+g0, -1, +1, -1 pattern) filtered by F
        void algebraicCode(int16_t index, int16_t sign, int16_t shift, const int16_t* F, int16_t* code) {
            const int16_t GAIN_I0 = 2896; // Q11
            int pos0 = (index & 31) << 1;
            int pos1 = ((index & 224) >> 2) + 2;
            int pos2 = ((index & 1792) >> 5) + 4;
            int pos3 = ((index & 14336) >> 8) + 6;
            const int16_t* f = F - shift;
            for (int i = 0; i < 60; i++) {
                int32_t t = L_mult0(f[i - pos0], GAIN_I0);
                t = sub_sh(t, f[i - pos1], 11);
                t = add_sh(t, f[i - pos2], 11);
                t = sub_sh(t, f[i - pos3], 11);
                if (sign) { t = L_negate(t); }
                code[i] = store_hi(t, 5);
            }
        }

    }

    // ---- Decoder ----

    void AcelpDecoder::reset() {
        static const int16_t LSP_INIT[P] = { 30000, 26000, 21000, 15000, 8000, 0, -8000, -15000, -21000, -26000 };
        memset(oldExc, 0, sizeof(oldExc));
        memcpy(lspOld, LSP_INIT, sizeof(lspOld));
        memset(lspNew, 0, sizeof(lspNew));
        memset(memSyn, 0, sizeof(memSyn));
        memset(oldParm, 0, sizeof(oldParm));
        oldT0 = 60;
        lastEnerPit = lastEnerCod = 0;
        weightFactors(24576, fGamma3); // 0.75
        weightFactors(27853, fGamma4); // 0.85
    }

    void AcelpDecoder::decodeLsp(const int16_t* idx) {
        int16_t* lsp = lspNew;
        memcpy(lsp, &acelp::LSP_DICO1[idx[0] * 3], 3 * sizeof(int16_t));
        memcpy(lsp + 3, &acelp::LSP_DICO2[idx[1] * 3], 3 * sizeof(int16_t));
        memcpy(lsp + 6, &acelp::LSP_DICO3[idx[2] * 4], 4 * sizeof(int16_t));
        // Minimum distance around the split points (50 Hz at ~1000 and ~1600 Hz)
        int16_t t = add(sub(917, lsp[2]), lsp[3]);
        if (t > 0) {
            t = shr(t, 1);
            lsp[2] = add(lsp[2], t);
            lsp[3] = sub(lsp[3], t);
        }
        t = add(sub(1245, lsp[5]), lsp[6]);
        if (t > 0) {
            t = shr(t, 1);
            lsp[5] = add(lsp[5], t);
            lsp[6] = sub(lsp[6], t);
        }
        // Out of order: keep the previous frame's LSPs
        for (int i = 0; i < 9; i++) {
            if (sub(lsp[i], lsp[i + 1]) <= 0) {
                memcpy(lsp, lspOld, sizeof(lspNew));
                return;
            }
        }
    }

    int16_t AcelpDecoder::decodeGains(int16_t index, bool bfi, const int16_t* a, const int16_t* pitchExc, const int16_t* code,
                                      int16_t& gainPit, int16_t& gainCode) {
        int16_t e, f;
        int32_t t = lpcGain(a);
        int expLpc = norm_l(t);
        int16_t enerLpc = extract_h(L_shl(t, expLpc));

        // log2 energy of the adaptive codebook contribution through 1/A(z)
        t = 1;
        for (int i = 0; i < L_SUBFR; i++) { t = L_mac0(t, pitchExc[i], pitchExc[i]); }
        int expPlt = norm_l(t);
        int16_t enerPlt = extract_h(L_shl(t, expPlt));
        t = L_mult0(enerPlt, enerLpc);
        expPlt += expLpc;
        log2fx(t, e, f);
        t = Load_sh16(e);
        t = add_sh(t, f, 1);
        t = sub_sh16(t, (int16_t)expPlt);
        t = add_sh(t, 1710, 8);
        enerPlt = extract_l(L_shr(t, 8));

        // log2 energy of the algebraic code through 1/A(z)
        t = 0;
        for (int i = 0; i < L_SUBFR; i++) { t = L_mac0(t, code[i], code[i]); }
        int16_t enerC = extract_h(t);
        t = L_mult0(enerC, enerLpc);
        log2fx(t, e, f);
        t = Load_sh16(e);
        t = add_sh(t, f, 1);
        t = sub_sh16(t, (int16_t)expLpc);
        t = sub_sh(t, 4434, 8);
        enerC = extract_l(L_shr(t, 8));

        if (bfi) {
            lastEnerPit = sub(lastEnerPit, 128);
            if (lastEnerPit < 0) { lastEnerPit = 0; }
            lastEnerCod = sub(lastEnerCod, 128);
            if (lastEnerCod < 0) { lastEnerCod = 0; }
        }
        else {
            // Predicted energies: 0.5 * own + 0.25 * other - 3.0, not below 0 (Q8)
            t = Load_sh(lastEnerPit, 8);
            t = add_sh(t, lastEnerCod, 7);
            t = sub_sh(t, 768, 9);
            if (t < 0) { t = 0; }
            int16_t predPit = store_hi(t, 7);
            t = Load_sh(lastEnerCod, 8);
            t = add_sh(t, lastEnerPit, 7);
            t = sub_sh(t, 768, 9);
            if (t < 0) { t = 0; }
            int16_t predCod = store_hi(t, 7);

            int j = index << 1;
            lastEnerPit = add(acelp::QUA_ENER[j], predPit);
            lastEnerCod = add(acelp::QUA_ENER[j + 1], predCod);
            if (lastEnerPit > 6912) { lastEnerPit = 6912; }
            if (lastEnerCod > 6400) { lastEnerCod = 6400; }
        }

        // gain = 2^(0.5 * (target - actual)), pitch gain limited to 1.2 (Q12)
        t = Load_sh(lastEnerPit, 6);
        t = sub_sh(t, enerPlt, 6);
        t = add_sh(t, 12, 15);
        L_extract(t, e, f);
        t = pow2fx(e, f);
        if (t > 4915) { t = 4915; }
        gainPit = extract_l(t);

        t = Load_sh(lastEnerCod, 6);
        t = sub_sh(t, enerC, 6);
        L_extract(t, e, f);
        gainCode = extract_l(pow2fx(e, f));
        return index;
    }

    void AcelpDecoder::decode(const uint8_t* bits, bool bad, int16_t* synth) {
        // Unpack the 23 parameters: LSP 8+9+9, then per subframe pitch (8 or 5), code 14, sign, shift, gains 6
        static const int NBITS[N_PARM] = { 8, 9, 9, 8, 14, 1, 1, 6, 5, 14, 1, 1, 6, 5, 14, 1, 1, 6, 5, 14, 1, 1, 6 };
        int16_t parm[N_PARM];
        for (int i = 0, b = 0; i < N_PARM; i++) {
            int v = 0;
            for (int k = 0; k < NBITS[i]; k++) { v = (v << 1) | (bits[b++] & 1); }
            parm[i] = (int16_t)v;
        }

        if (!bad) {
            decodeLsp(parm);
            memcpy(oldParm, parm, sizeof(parm));
        }
        else {
            for (int i = 1; i < P; i++) { lspNew[i] = lspOld[i]; } // as specified: lspNew[0] is kept
            memcpy(parm, oldParm, sizeof(parm));
        }

        int16_t aT[(P + 1) * 4];
        interpolateLpc(lspOld, lspNew, aT);
        memcpy(lspOld, lspNew, sizeof(lspOld));

        int16_t* exc = oldExc + PIT_MAX + L_INTER;
        int16_t zeroF[L_SUBFR + 64];
        int16_t* F = zeroF + 64;
        memset(zeroF, 0, sizeof(zeroF));
        int16_t code[L_SUBFR + 4];
        int16_t ap3[P + 1], ap4[P + 1];
        int t0 = oldT0, t0Frac = 0, t0Min = 0, t0Max = 0;
        const int16_t* prm = parm + 3;
        const int16_t* A = aT;

        for (int sf = 0; sf < L_FRAME; sf += L_SUBFR) {
            int16_t index = *prm++;
            if (sf == 0) {
                if (!bad) {
                    if (index < 197) {
                        t0 = add(mult(add(index, 2), 10923), 19);
                        t0Frac = add(index, sub(58, (int16_t)(3 * t0)));
                    }
                    else {
                        t0 = sub(index, 112);
                        t0Frac = 0;
                    }
                }
                else {
                    t0 = oldT0;
                    t0Frac = 0;
                }
                t0Min = t0 - 5;
                if (t0Min < 20) { t0Min = 20; }
                t0Max = t0Min + 9;
                if (t0Max > PIT_MAX) {
                    t0Max = PIT_MAX;
                    t0Min = t0Max - 9;
                }
            }
            else if (!bad) {
                int16_t i = sub(mult(add(index, 2), 10923), 1);
                t0 = t0Min + i;
                t0Frac = sub(index, add((int16_t)(3 * i), 2));
            }

            pitchPredict(&exc[sf], t0, t0Frac, L_SUBFR);

            // Noise-shaping filter F = Ap3(z)/Ap4(z), with pitch sharpening 0.8 at lag T0
            weightLpc(A, fGamma3, ap3);
            weightLpc(A, fGamma4, ap4);
            for (int i = 0; i <= P; i++) { F[i] = ap3[i]; }
            for (int i = P + 1; i < L_SUBFR; i++) { F[i] = 0; }
            int16_t zmem[P] = { 0 };
            synthesis(ap4, F, F, L_SUBFR, zmem, false);
            for (int i = t0; i < L_SUBFR; i++) { F[i] = add(F[i], mult(F[i - t0], 26216)); }

            int16_t cIndex = *prm++;
            int16_t cSign = *prm++;
            int16_t cShift = *prm++;
            algebraicCode(cIndex, cSign, cShift, F, code);

            int16_t gainPit, gainCode;
            decodeGains(*prm++, bad, A, &exc[sf], code, gainPit, gainCode);

            for (int i = 0; i < L_SUBFR; i++) {
                int32_t t = L_mult0(exc[i + sf], gainPit);
                t = L_mac0(t, code[i], gainCode);
                exc[i + sf] = (int16_t)L_shr_r(t, 12); // truncating store, as in the standard
            }
            synthesis(A, &exc[sf], &synth[sf], L_SUBFR, memSyn, true);
            A += P + 1;
        }

        memmove(oldExc, oldExc + L_FRAME, (PIT_MAX + L_INTER) * sizeof(int16_t));
        oldT0 = (int16_t)t0;

        // Post-processing: x2 with saturation
        for (int i = 0; i < L_FRAME; i++) { synth[i] = add(synth[i], synth[i]); }
    }

}
#endif // TETRA_NO_ACELP
