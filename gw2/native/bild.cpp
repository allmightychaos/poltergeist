// Vergleich per FFT: die Korrelation wird für jede Stelle des Bildschirms berechnet, es gibt keine Grobsuche, die einen
// Treffer übersehen könnte. Das Bild wird in Kacheln zerlegt, je zwei Vorlagen teilen sich eine Rücktransformation
// (Realteil und Imaginärteil), die Normierung kommt aus Summentabellen.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "bild.h"
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <emmintrin.h>
#include <xmmintrin.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <stdexcept>
#include <thread>

static const double SCALES[] = { 0.8, 0.9, 1.0, 1.1, 1.25, 1.5 };   // deckt Windows-Skalierung/Launcher-Größe ab

static std::string utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

template <class T> struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
};

Gray load_gray(const std::wstring& path) {
    Com<IWICImagingFactory> f;
    Com<IWICBitmapDecoder> d;
    Com<IWICBitmapFrameDecode> frame;
    Com<IWICFormatConverter> conv;
    UINT w = 0, h = 0;
    std::vector<uint8_t> bgr;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f.p)))
        && SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d.p))
        && SUCCEEDED(d->GetFrame(0, &frame.p))
        && SUCCEEDED(f->CreateFormatConverter(&conv.p))
        && SUCCEEDED(conv->Initialize(frame.p, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))
        && SUCCEEDED(conv->GetSize(&w, &h)) && w && h && w <= 16384 && h <= 16384;
    if (ok) {
        bgr.resize((size_t)w * h * 3);
        ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 3, (UINT)bgr.size(), bgr.data()));
    }
    if (!ok) throw std::runtime_error("FileNotFoundError('" + utf8(path) + "')");
    Gray g((int)w, (int)h);
    for (size_t i = 0; i < g.px.size(); i++)   // Gewichte wie cv2.cvtColor
        g.px[i] = (uint8_t)((bgr[3 * i] * 1868 + bgr[3 * i + 1] * 9617 + bgr[3 * i + 2] * 4899 + 8192) >> 14);
    return g;
}

// ---- Skalieren ----

struct Tap { int i; float w; };

static std::vector<std::vector<Tap>> taps(int src, int dst, double f) {
    std::vector<std::vector<Tap>> out(dst);
    double scale = 1.0 / f;
    for (int d = 0; d < dst; d++) {
        if (f < 1) {   // Flächenmittel
            double a = d * scale, b = a + scale, cell = std::min(scale, src - a);
            int s1 = (int)std::ceil(a), s2 = std::min((int)std::floor(b), src - 1);
            s1 = std::min(s1, s2);
            if (s1 - a > 1e-3) out[d].push_back({ s1 - 1, (float)((s1 - a) / cell) });
            for (int s = s1; s < s2; s++) out[d].push_back({ s, (float)(1.0 / cell) });
            if (b - s2 > 1e-3) out[d].push_back({ s2, (float)(std::min(std::min(b - s2, 1.0), cell) / cell) });
        } else {       // kubisch, A = -0,75
            float x = (float)((d + 0.5) * scale - 0.5);
            int s = (int)std::floor(x);
            x -= s;
            const float A = -0.75f;
            float c[4];
            c[0] = ((A * (x + 1) - 5 * A) * (x + 1) + 8 * A) * (x + 1) - 4 * A;
            c[1] = ((A + 2) * x - (A + 3)) * x * x + 1;
            c[2] = ((A + 2) * (1 - x) - (A + 3)) * (1 - x) * (1 - x) + 1;
            c[3] = 1.f - c[0] - c[1] - c[2];
            for (int k = 0; k < 4; k++) out[d].push_back({ std::max(0, std::min(src - 1, s - 1 + k)), c[k] });
        }
    }
    return out;
}

Gray resize(const Gray& src, double f) {
    if (f == 1.0) return src;
    Gray out((int)std::lrint(src.w * f), (int)std::lrint(src.h * f));
    auto tx = taps(src.w, out.w, f), ty = taps(src.h, out.h, f);
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++) {
            float v = 0;
            for (const Tap& r : ty[y])
                for (const Tap& c : tx[x]) v += r.w * c.w * src.px[(size_t)r.i * src.w + c.i];
            out.px[(size_t)y * out.w + x] = (uint8_t)std::max(0L, std::min(255L, std::lrint(v)));
        }
    return out;
}

Templates load_templates(const std::wstring& dir) {
    // Deutsch und Englisch. Nur das Innere des Knopfs, ohne Hintergrund (der wechselt mit dem Launcher-Theme).
    static const wchar_t* const NAMES[2][2] = { { L"anmelden-gw2", L"login-gw2-en" }, { L"spielen-gw2", L"play-gw2-en" } };
    Templates t;
    std::vector<Gray>* out[2] = { &t.login, &t.play };
    std::wstring base = dir.empty() ? L"." : dir;
    if (base.back() != L'\\' && base.back() != L'/') base += L'\\';
    for (int button = 0; button < 2; button++) {
        for (const wchar_t* name : NAMES[button])
            for (const wchar_t* ext : { L".png", L".jpg" }) {
                std::wstring p = base + name + ext;
                if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
                out[button]->push_back(load_gray(p));
                break;
            }
        if (out[button]->empty()) throw std::runtime_error("FileNotFoundError('" + utf8(base + NAMES[button][0] + L".png") + "')");
    }
    return t;
}

// ---- FFT über den Zeilenindex: jede Schmetterlingsoperation läuft mit SSE2 über eine ganze Zeile ----

struct Twiddle {
    std::vector<float> c, s;
    explicit Twiddle(int n) : c(n / 2), s(n / 2) {
        for (int k = 0; k < n / 2; k++) {
            double a = -6.283185307179586 * k / n;
            c[k] = (float)std::cos(a);
            s[k] = (float)std::sin(a);
        }
    }
};

// vorwärts (Ergebnis in Bit-umgekehrter Reihenfolge) bzw. rückwärts (Eingabe in dieser Reihenfolge), ohne 1/n
static void fft(float* re, float* im, int rows, int cols, const Twiddle& tw, bool inverse) {
    for (int len = inverse ? 2 : rows; len >= 2 && len <= rows; len = inverse ? len * 2 : len / 2) {
        int half = len / 2, stride = rows / len;
        for (int start = 0; start < rows; start += len)
            for (int k = 0; k < half; k++) {
                __m128 wr = _mm_set1_ps(tw.c[k * stride]), wi = _mm_set1_ps(inverse ? -tw.s[k * stride] : tw.s[k * stride]);
                float *ar = re + (size_t)(start + k) * cols, *ai = im + (size_t)(start + k) * cols;
                float *br = ar + (size_t)half * cols, *bi = ai + (size_t)half * cols;
                for (int x = 0; x < cols; x += 4) {
                    __m128 xr = _mm_loadu_ps(ar + x), xi = _mm_loadu_ps(ai + x), yr = _mm_loadu_ps(br + x), yi = _mm_loadu_ps(bi + x);
                    if (inverse) {
                        __m128 tr = _mm_sub_ps(_mm_mul_ps(yr, wr), _mm_mul_ps(yi, wi)), ti = _mm_add_ps(_mm_mul_ps(yr, wi), _mm_mul_ps(yi, wr));
                        _mm_storeu_ps(ar + x, _mm_add_ps(xr, tr));
                        _mm_storeu_ps(ai + x, _mm_add_ps(xi, ti));
                        _mm_storeu_ps(br + x, _mm_sub_ps(xr, tr));
                        _mm_storeu_ps(bi + x, _mm_sub_ps(xi, ti));
                    } else {
                        __m128 dr = _mm_sub_ps(xr, yr), di = _mm_sub_ps(xi, yi);
                        _mm_storeu_ps(ar + x, _mm_add_ps(xr, yr));
                        _mm_storeu_ps(ai + x, _mm_add_ps(xi, yi));
                        _mm_storeu_ps(br + x, _mm_sub_ps(_mm_mul_ps(dr, wr), _mm_mul_ps(di, wi)));
                        _mm_storeu_ps(bi + x, _mm_add_ps(_mm_mul_ps(dr, wi), _mm_mul_ps(di, wr)));
                    }
                }
            }
    }
}

static void transpose(const float* in, float* out, int rows, int cols) {   // beide Seiten durch 4 teilbar
    for (int y = 0; y < rows; y += 4)
        for (int x = 0; x < cols; x += 4) {
            __m128 a = _mm_loadu_ps(in + (size_t)y * cols + x), b = _mm_loadu_ps(in + (size_t)(y + 1) * cols + x);
            __m128 c = _mm_loadu_ps(in + (size_t)(y + 2) * cols + x), d = _mm_loadu_ps(in + (size_t)(y + 3) * cols + x);
            _MM_TRANSPOSE4_PS(a, b, c, d);
            _mm_storeu_ps(out + (size_t)x * rows + y, a);
            _mm_storeu_ps(out + (size_t)(x + 1) * rows + y, b);
            _mm_storeu_ps(out + (size_t)(x + 2) * rows + y, c);
            _mm_storeu_ps(out + (size_t)(x + 3) * rows + y, d);
        }
}

// Kachel mit H Zeilen und W Spalten. Das Spektrum liegt transponiert vor (W Zeilen, H Spalten).
struct Plan {
    int W, H;
    Twiddle tw, th;
    Plan(int w, int h) : W(w), H(h), tw(w), th(h) {}
    void forward(float* re, float* im, float* sre, float* sim) const {
        fft(re, im, H, W, th, false);
        transpose(re, sre, H, W);
        transpose(im, sim, H, W);
        fft(sre, sim, W, H, tw, false);
    }
    void backward(float* sre, float* sim, float* re, float* im) const {
        fft(sre, sim, W, H, tw, true);
        transpose(sre, re, W, H);
        transpose(sim, im, W, H);
        fft(re, im, H, W, th, true);
    }
};

// ---- Vergleich ----

struct Best { double score = -2; int x = 0, y = 0; };   // linke obere Ecke

static bool better(double s, int x, int y, const Best& b) {   // bei Gleichstand die erste Stelle, zeilenweise
    return s > b.score || (s == b.score && (y < b.y || (y == b.y && x < b.x)));
}

struct Kernel { const Gray* t; double norm; };

static std::vector<Best> match_all(const Gray& img, const std::vector<const Gray*>& tpls) {
    std::vector<Best> result(tpls.size());
    std::vector<Kernel> k;
    std::vector<size_t> index;
    int maxw = 0, maxh = 0, minw = img.w, minh = img.h;
    for (size_t i = 0; i < tpls.size(); i++) {
        const Gray& t = *tpls[i];
        if (t.w < 1 || t.h < 1 || t.w > img.w || t.h > img.h) continue;
        k.push_back({ &t, 0 });
        index.push_back(i);
        maxw = std::max(maxw, t.w);
        maxh = std::max(maxh, t.h);
        minw = std::min(minw, t.w);
        minh = std::min(minh, t.h);
    }
    if (k.empty()) return result;

    int W = 512, H = 256;
    while (W < 2 * maxw) W *= 2;
    while (H < 2 * maxh) H *= 2;
    const Plan plan(W, H);
    const size_t N = (size_t)W * H;

    // Vorlagen: Mittelwert abziehen, je zwei als t1 - i*t2 transformieren
    size_t pairs = (k.size() + 1) / 2;
    std::vector<float> kre(pairs * N), kim(pairs * N);
    {
        std::vector<float> re(N), im(N);
        for (size_t p = 0; p < pairs; p++) {
            std::fill(re.begin(), re.end(), 0.f);
            std::fill(im.begin(), im.end(), 0.f);
            for (size_t j = 2 * p; j < std::min(k.size(), 2 * p + 2); j++) {
                const Gray& t = *k[j].t;
                double sum = 0, sq = 0;
                for (uint8_t v : t.px) sum += v;
                double mean = sum / t.px.size();
                for (int y = 0; y < t.h; y++)
                    for (int x = 0; x < t.w; x++) {
                        double v = t.px[(size_t)y * t.w + x] - mean;
                        sq += v * v;
                        if (j % 2 == 0) re[(size_t)y * W + x] = (float)v;
                        else im[(size_t)y * W + x] = (float)-v;
                    }
                k[j].norm = std::sqrt(sq);
            }
            plan.forward(re.data(), im.data(), &kre[p * N], &kim[p * N]);
        }
    }

    // Summentabellen (die 32-Bit-Summe darf überlaufen, die Differenz je Fenster stimmt trotzdem)
    size_t S = (size_t)img.w + 1;
    std::vector<uint32_t> sum(S * (img.h + 1), 0);
    std::vector<uint64_t> sq(S * (img.h + 1), 0);
    for (int y = 0; y < img.h; y++) {
        uint32_t rs = 0;
        uint64_t rq = 0;
        for (int x = 0; x < img.w; x++) {
            uint32_t v = img.px[(size_t)y * img.w + x];
            rs += v;
            rq += v * v;
            sum[(y + 1) * S + x + 1] = sum[y * S + x + 1] + rs;
            sq[(y + 1) * S + x + 1] = sq[y * S + x + 1] + rq;
        }
    }

    int stepx = W - maxw + 1, stepy = H - maxh + 1;
    int nx = (img.w - minw) / stepx + 1, ny = (img.h - minh) / stepy + 1;
    std::atomic<int> next(0);
    std::mutex lock;

    auto work = [&] {
        std::vector<float> re(N), im(N), fre(N), fim(N), pre(N), pim(N);
        std::vector<Best> best(k.size());
        for (int tile; (tile = next++) < nx * ny;) {
            int x0 = tile % nx * stepx, y0 = tile / nx * stepy;
            int cw = std::min(W, img.w - x0), ch = std::min(H, img.h - y0);
            double total = 0;
            for (int y = 0; y < ch; y++)
                for (int x = 0; x < cw; x++) total += img.px[(size_t)(y0 + y) * img.w + x0 + x];
            float mean = (float)(total / ((double)cw * ch));   // ändert nichts am Ergebnis, verringert Rundungsfehler
            std::fill(re.begin(), re.end(), 0.f);
            std::fill(im.begin(), im.end(), 0.f);
            for (int y = 0; y < ch; y++)
                for (int x = 0; x < cw; x++) re[(size_t)y * W + x] = img.px[(size_t)(y0 + y) * img.w + x0 + x] - mean;
            plan.forward(re.data(), im.data(), fre.data(), fim.data());
            for (size_t p = 0; p < pairs; p++) {
                const float *br = &kre[p * N], *bi = &kim[p * N];
                for (size_t i = 0; i < N; i += 4) {   // Bild * konjugierte Vorlage
                    __m128 ar = _mm_loadu_ps(&fre[i]), ai = _mm_loadu_ps(&fim[i]), cr = _mm_loadu_ps(br + i), ci = _mm_loadu_ps(bi + i);
                    _mm_storeu_ps(&pre[i], _mm_add_ps(_mm_mul_ps(ar, cr), _mm_mul_ps(ai, ci)));
                    _mm_storeu_ps(&pim[i], _mm_sub_ps(_mm_mul_ps(ai, cr), _mm_mul_ps(ar, ci)));
                }
                plan.backward(pre.data(), pim.data(), re.data(), im.data());
                for (size_t j = 2 * p; j < std::min(k.size(), 2 * p + 2); j++) {
                    const Gray& t = *k[j].t;
                    const float* corr = j % 2 == 0 ? re.data() : im.data();
                    int ex = std::min(stepx, img.w - t.w - x0 + 1), ey = std::min(stepy, img.h - t.h - y0 + 1);
                    int64_t n = (int64_t)t.w * t.h;
                    double norm = k[j].norm, norm2 = norm * norm;
                    Best& b = best[j];
                    for (int y = 0; y < ey; y++) {
                        const uint32_t *s0 = &sum[(y0 + y) * S + x0], *s1 = s0 + t.h * S;
                        const uint64_t *q0 = &sq[(y0 + y) * S + x0], *q1 = q0 + t.h * S;
                        for (int x = 0; x < ex; x++) {
                            double num = corr[(size_t)y * W + x] / (double)N;
                            int64_t s = (uint32_t)(s1[x + t.w] - s1[x] - s0[x + t.w] + s0[x]);
                            int64_t q = (int64_t)(q1[x + t.w] - q1[x] - q0[x + t.w] + q0[x]);
                            double var = (double)(n * q - s * s) / (double)n;
                            // liegt sicher nicht über dem bisher Besten: Wurzel sparen
                            if (b.score > 0 && (num <= 0 || num * num < b.score * b.score * var * norm2)) continue;
                            double score = var > 0 && norm > 0 ? num / (std::sqrt(var) * norm) : 0;
                            if (std::fabs(score) > 1) score = std::fabs(score) < 1.125 ? (score > 0 ? 1.0 : -1.0) : 0;
                            if (better(score, x0 + x, y0 + y, b)) b = { score, x0 + x, y0 + y };
                        }
                    }
                }
            }
        }
        std::lock_guard<std::mutex> g(lock);
        for (size_t j = 0; j < k.size(); j++)
            if (better(best[j].score, best[j].x, best[j].y, result[index[j]])) result[index[j]] = best[j];
    };

    // Ohne Threads wäre ein Durchlauf bei 2560x1440 langsamer als bisher mit OpenCV
    unsigned threads = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (unsigned i = 1; i < threads && (int)i < nx * ny; i++) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
    return result;
}

void find_buttons(const Gray& screen, const Templates& tpl, Match& login, Match& play) {
    const std::vector<Gray>* in[2] = { &tpl.login, &tpl.play };
    std::vector<Gray> scaled;
    for (auto list : in)
        for (const Gray& t : *list)
            for (double s : SCALES) scaled.push_back(resize(t, s));
    std::vector<const Gray*> ptr;
    for (const Gray& g : scaled) ptr.push_back(&g);
    std::vector<Best> best = match_all(screen, ptr);

    Match* out[2] = { &login, &play };
    size_t i = 0;
    for (int button = 0; button < 2; button++) {
        Match top;
        for (size_t n = 0; n < in[button]->size(); n++) {
            Match m;
            for (size_t s = 0; s < _countof(SCALES); s++, i++)
                if (best[i].score > m.score) m = { best[i].score, true, best[i].x + scaled[i].w / 2, best[i].y + scaled[i].h / 2 };
            if (n == 0 || m.score > top.score) top = m;
        }
        *out[button] = top;
    }
}
