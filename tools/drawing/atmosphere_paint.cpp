// Parameterized procedural atmosphere & water-streak painter (OpenCV + C++).
// Generalized from /tmp/paint.cpp and /tmp/fill24.cpp.
//
// Capabilities:
//   - Multi-octave cubic-upsampled Gaussian value noise
//   - Optional Telea inpainting of flat artifact pixels inside a region
//   - Soft Gaussian/smoothstep mist & fog layering
//   - Anti-aliased capsule-brush streaks & spray droplets
//   - Optional warm-channel foreground preservation (protects skin tones)
//
// Build: make (see tools/Makefile)
// Usage:
//   ./atmosphere_paint in.png out.png --mode mist --box 100,100,400,260 \
//       --color 245,248,255 --strength 0.45 --seed 239
//   ./atmosphere_paint in.png out.png --mode rain --box 200,0,300,320 \
//       --streams 22 --drift 0.14 --color 255,255,255 --seed 42
#include <opencv2/opencv.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace cv;
using C = Vec3f;

static float sat(float v) { return std::clamp(v, 0.f, 1.f); }
static float smooth(float v) { v = sat(v); return v * v * (3.f - 2.f * v); }
static float bell(float x) { return std::exp(-x * x); }

static void blend(C& dst, const C& src, float a) { dst += (src - dst) * sat(a); }

static void draw_capsule(Mat& im, float x, float y, float dx, float dy, float w, float a, const C& color) {
    float len = std::hypot(dx, dy) + 1e-4f;
    float ux = dx / len, uy = dy / len;
    int y0 = std::max(0, int(std::min(y, y + dy) - w - 2));
    int y1 = std::min(im.rows - 1, int(std::max(y, y + dy) + w + 2));
    int x0 = std::max(0, int(std::min(x, x + dx) - w - 2));
    int x1 = std::min(im.cols - 1, int(std::max(x, x + dx) + w + 2));
    for (int j = y0; j <= y1; ++j) {
        for (int i = x0; i <= x1; ++i) {
            float u = (i - x) * ux + (j - y) * uy;
            float v = (i - x) * uy - (j - y) * ux;
            float dist = std::hypot(v, u - std::clamp(u, 0.f, len));
            float cov = sat(w + 0.55f - dist) * std::min(1.f, w * 2.f);
            if (cov > 0.f) blend(im.at<C>(j, i), color, a * cov);
        }
    }
}

static Mat build_fbm(Size sz, RNG& rng) {
    Mat n = Mat::zeros(sz, CV_32F);
    for (int k : {64, 32, 16, 8, 4, 2}) {
        int gh = std::max(2, sz.height / k + 1);
        int gw = std::max(2, sz.width / k + 1);
        Mat layer(gh, gw, CV_32F), up;
        rng.fill(layer, RNG::NORMAL, 0.f, std::pow(k / 64.f, 0.60f));
        resize(layer, up, sz, 0, 0, INTER_CUBIC);
        n += up;
    }
    return n;
}

static Rect parse_rect(const std::string& s, Size sz) {
    int x = 0, y = 0, w = sz.width, h = sz.height;
    std::sscanf(s.c_str(), "%d,%d,%d,%d", &x, &y, &w, &h);
    return Rect(x, y, w, h) & Rect(0, 0, sz.width, sz.height);
}

static C parse_bgr(const std::string& s) {
    int r = 250, g = 248, b = 235;
    std::sscanf(s.c_str(), "%d,%d,%d", &r, &g, &b);
    return C(float(b), float(g), float(r));
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr,
            "Usage: %s <in.png> <out.png> [--mode mist|rain|both] [--box X,Y,W,H] "
            "[--color R,G,B] [--strength 0.45] [--streams 20] [--drift 0.12] "
            "[--feather 24] [--preserve-warm 0|1] [--warm-thresh 10] [--warm-soft 0] "
            "[--stop-dark 0] [--grain 0] [--spray 0] [--inpaint-luma 0] [--seed 239]\n",
            argv[0]);
        return 1;
    }

    std::string in_path = argv[1], out_path = argv[2];
    std::string mode = "mist", box_s = "", color_s = "245,248,255";
    float strength = 0.45f, drift = 0.12f, feather = 24.f;
    float warm_thresh = 10.f, warm_soft = 0.f, grain = 0.f;
    int streams = 20, seed = 239, preserve_warm = 0, inpaint_luma = 0;
    int stop_dark = 0, spray = 0;

    for (int i = 3; i + 1 < argc; i += 2) {
        std::string k = argv[i], v = argv[i + 1];
        if (k == "--mode") mode = v;
        else if (k == "--box") box_s = v;
        else if (k == "--color") color_s = v;
        else if (k == "--strength") strength = std::stof(v);
        else if (k == "--drift") drift = std::stof(v);
        else if (k == "--feather") feather = std::stof(v);
        else if (k == "--streams") streams = std::stoi(v);
        else if (k == "--preserve-warm") preserve_warm = std::stoi(v);
        else if (k == "--warm-thresh") warm_thresh = std::stof(v);
        else if (k == "--warm-soft") warm_soft = std::stof(v);
        else if (k == "--stop-dark") stop_dark = std::stoi(v);
        else if (k == "--grain") grain = std::stof(v);
        else if (k == "--spray") spray = std::stoi(v);
        else if (k == "--inpaint-luma") inpaint_luma = std::stoi(v);
        else if (k == "--seed") seed = std::stoi(v);
    }

    Mat src8 = imread(in_path, IMREAD_COLOR);
    if (src8.empty()) {
        std::fprintf(stderr, "Failed to read %s\n", in_path.c_str());
        return 1;
    }

    Mat orig, im;
    src8.convertTo(orig, CV_32FC3);
    im = orig.clone();
    RNG rng(seed);
    Rect box = box_s.empty() ? Rect(0, 0, im.cols, im.rows) : parse_rect(box_s, im.size());
    C tint = parse_bgr(color_s);
    Mat noise = build_fbm(im.size(), rng);

    if (inpaint_luma > 0) {
        Mat bad = Mat::zeros(im.size(), CV_8U);
        for (int y = box.y; y < box.br().y; ++y) {
            for (int x = box.x; x < box.br().x; ++x) {
                C c = im.at<C>(y, x);
                float luma = 0.114f * c[0] + 0.587f * c[1] + 0.299f * c[2];
                if (luma >= inpaint_luma && (!preserve_warm || c[2] <= c[0] + warm_thresh)) {
                    bad.at<uchar>(y, x) = 255;
                }
            }
        }
        Mat tmp8, clean8;
        im.convertTo(tmp8, CV_8UC3);
        inpaint(tmp8, bad, clean8, 4, INPAINT_TELEA);
        clean8.convertTo(clean8, CV_32FC3);
        clean8.copyTo(im, bad);
    }

    if (mode == "mist" || mode == "both") {
        float cx = box.x + box.width * 0.5f;
        float cy = box.y + box.height * 0.55f;
        for (int x = box.x; x < box.br().x; ++x) {
            float fx = smooth((x - box.x) / feather) * smooth((box.br().x - 1 - x) / feather);
            for (int y = box.y; y < box.br().y; ++y) {
                C o = orig.at<C>(y, x);
                // Column-wise stop at dark outline / warm foreground (from mist24.cpp)
                if (stop_dark > 0 && (o[0] < float(stop_dark) || (preserve_warm && o[2] > o[0] + warm_thresh))) {
                    break;
                }
                float fy = smooth((y - box.y) / feather) * smooth((box.br().y - 1 - y) / feather);
                float n = noise.at<float>(y, x);
                float wave = 10.f * std::sin(x * 0.023f);
                float cloud = bell((y - cy - wave + 12.f * n) / std::max(16.f, box.height * 0.35f)) *
                              bell((x - cx + 10.f * n) / std::max(16.f, box.width * 0.52f));
                float alpha = strength * fx * fy * sat(0.25f + 0.85f * cloud) * sat(1.f + 0.18f * n);
                C target = tint;
                if (grain > 0.f) {
                    float g = float(rng.gaussian(grain));
                    target += C(g, g, g);
                }
                blend(im.at<C>(y, x), target, alpha);
            }
        }
    }

    if (mode == "rain" || mode == "both") {
        auto rnd = [&]() { return rng.uniform(0.f, 1.f); };
        auto norm = [&]() { return rng.gaussian(1.f); };
        for (int s = 0; s < streams; ++s) {
            float sx = box.x + (s + 0.5f + norm() * 0.2f) * (box.width / float(std::max(1, streams)));
            float reach = box.height * (0.45f + 0.55f * rnd());
            float w = 0.45f + 0.55f * rnd();
            for (int pass = 0; pass < 3; ++pass) {
                float off = pass == 0 ? 0.f : norm() * 2.5f;
                for (float ly = 0.f; ly < reach;) {
                    float t = ly / reach;
                    float seg = 3.f + rnd() * rnd() * 34.f;
                    float px = sx + ly * drift + off + std::sin(0.06f * ly + sx) * 0.45f;
                    float py = box.y + ly;
                    float a = (0.5f + 0.45f * rnd()) * (1.f - 0.6f * t) * (pass == 0 ? 0.85f : 0.48f);
                    if (pass == 0) draw_capsule(im, px, py, drift * seg, seg, 2.2f, a * 0.18f, tint);
                    draw_capsule(im, px, py, drift * seg, seg, w * (pass == 0 ? 1.f : 0.5f), a, C(255, 255, 255));
                    ly += seg + rnd() * (pass ? 16.f : 4.f) * (1.f + 2.5f * t);
                }
            }
        }
        // Micro spray droplets near source/top edge (from paint.cpp)
        if (spray > 0) {
            float cx = box.x + box.width * 0.5f;
            float sx_sigma = std::max(8.f, box.width * 0.26f);
            float sy_sigma = std::max(8.f, box.height * 0.28f);
            for (int i = 0; i < spray; ++i) {
                float px = cx + norm() * sx_sigma;
                float py = box.y + std::fabs(norm()) * sy_sigma;
                if (px < box.x || px >= box.br().x || py < box.y || py >= box.br().y) continue;
                float l = rnd() * rnd() * 2.0f;
                draw_capsule(im, px, py, drift * l, l, 0.2f + rnd() * 0.62f, 0.18f + 0.61f * rnd(), C(255, 255, 255));
            }
        }
    }

    if (preserve_warm) {
        for (int y = 0; y < im.rows; ++y) {
            for (int x = 0; x < im.cols; ++x) {
                C o = orig.at<C>(y, x);
                float diff = o[2] - o[0];
                if (warm_soft > 0.f) {
                    float w = smooth((diff - warm_thresh) / warm_soft);
                    if (w > 0.f) blend(im.at<C>(y, x), o, w);
                } else if (diff > warm_thresh) {
                    im.at<C>(y, x) = o;
                }
            }
        }
    }

    Mat out8;
    im.convertTo(out8, CV_8UC3);
    imwrite(out_path, out8);
    std::printf("Painted mode=%s box=%d,%d,%d,%d -> %s\n",
                mode.c_str(), box.x, box.y, box.width, box.height, out_path.c_str());
    return 0;
}
