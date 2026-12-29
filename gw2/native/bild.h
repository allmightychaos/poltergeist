// Graubilder: laden (WIC), skalieren wie cv2.resize und vergleichen wie cv2.matchTemplate mit TM_CCOEFF_NORMED.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Gray {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    Gray() = default;
    Gray(int w_, int h_, uint8_t v = 0) : w(w_), h(h_), px((size_t)w_ * h_, v) {}
};

struct Match {
    double score = 0.0;
    bool found = false;   // false: nirgends eine Güte über 0
    int x = 0, y = 0;     // Mitte des Treffers
};

Gray load_gray(const std::wstring& path);                  // COM muss initialisiert sein
Gray resize(const Gray& src, double f);                    // verkleinern wie INTER_AREA, vergrößern wie INTER_CUBIC

// Je Knopf alle vorhandenen Vorlagen. .png geht vor .jpg; eine Sprache darf fehlen, ein ganzer Knopf nicht.
struct Templates { std::vector<Gray> login, play; };
Templates load_templates(const std::wstring& dir);

// Bester Treffer je Knopf: alle Vorlagen über alle Skalierungen, die beste zählt.
void find_buttons(const Gray& screen, const Templates& tpl, Match& login, Match& play);
