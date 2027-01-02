#include "cvspeak/ui.h"

#include <cmath>

namespace cvspeak {

namespace {

constexpr int W = Framebuffer::kWidth;
constexpr int kHeaderRule = 9;   // y of the line under the header
constexpr float kPercentStep = 0.05f;

// Tiny formatter (no printf: keeps the firmware small and allocation-free).
struct Text {
    char buf[32];
    int n = 0;
    Text() { buf[0] = 0; }
    Text& add(const char* s) {
        while (*s && n < 31) buf[n++] = *s++;
        buf[n] = 0;
        return *this;
    }
    Text& add(int v, int minDigits = 1) {
        char tmp[12];
        int k = 0;
        const bool neg = v < 0;
        unsigned u = neg ? 0u - static_cast<unsigned>(v) : static_cast<unsigned>(v);
        do {
            tmp[k++] = static_cast<char>('0' + u % 10);
            u /= 10;
        } while (u && k < 11);
        while (k < minDigits && k < 11) tmp[k++] = '0';
        if (neg && n < 31) buf[n++] = '-';
        while (k && n < 31) buf[n++] = tmp[--k];
        buf[n] = 0;
        return *this;
    }
    const char* str() const { return buf; }
};

int countFor(const Bank& b, Mode m) { return selectsPhrase(m) ? b.numPhrases() : b.numWords(); }

int percent(float v) { return static_cast<int>(std::lround(v * 100.f)); }

int clampTune(int cents) { return cents < -kMaxTune ? -kMaxTune : (cents > kMaxTune ? kMaxTune : cents); }

float stepPercent(float v, int detents) {
    v = std::round(v / kPercentStep + static_cast<float>(detents)) * kPercentStep;
    return v < 0.f ? 0.f : (v > 1.f ? 1.f : v);
}

void drawRight(Framebuffer& fb, int y, const char* s, int right = W) {
    fb.drawText(right - Framebuffer::textWidth(s), y, s);
}

void drawCentered(Framebuffer& fb, int y, const char* s, int scale = 1, bool on = true) {
    fb.drawText((W - Framebuffer::textWidth(s, scale)) / 2, y, s, scale, on);
}

// Header: "TITLE 03/13", then the SEL CV offset, and `right` at the right edge.
void drawHeader(Framebuffer& fb, const char* title, int index, int count, int cvOffset,
                const char* right = "") {
    Text t;
    t.add(title).add(" ").add(index + 1, 2).add("/").add(count, 2);
    int x = fb.drawText(0, 0, t.str());
    if (cvOffset != 0) {
        Text cv;
        cv.add("CV").add(cvOffset > 0 ? "+" : "").add(cvOffset);
        fb.drawText(x + Framebuffer::kAdvance, 0, cv.str());
    }
    drawRight(fb, 0, right);
    fb.hline(0, kHeaderRule, W);
}

}  // namespace

Selection resolveSelection(const Bank& bank, const Settings& s, int cvOffset, float cvVolts) {
    Selection r;
    switch (s.mode) {
        case Mode::Word:
            r.selected = wrapIndex(s.word + cvOffset, bank.numWords());
            r.cvOffset = cvOffset;
            break;
        case Mode::Phrase:
            r.selected = wrapIndex(s.phrase + cvOffset, bank.numPhrases());
            r.cvOffset = cvOffset;
            break;
        case Mode::Scan:
            r.selected = wrapIndex(s.phrase, bank.numPhrases());
            r.position = cvOffset;
            break;
        case Mode::Turing: {
            r.selected = wrapIndex(s.phrase, bank.numPhrases());
            const float c = s.change + cvVolts / 5.f;
            r.change = c < 0.f ? 0.f : (c > 1.f ? 1.f : c);
            break;
        }
    }
    return r;
}

const BankLibrary& Ui::builtinLibrary() {
    static const BankLibrary lib = [] {
        BankLibrary l;
        l.add(Bank::builtin());
        return l;
    }();
    return lib;
}

void Ui::setLibrary(const BankLibrary* library) {
    library_ = library && library->count() > 0 ? library : &builtinLibrary();
    clampSettings();
}

void Ui::clampSettings() {
    settings_.bank = wrapIndex(settings_.bank, library_->count());
    const int nw = bank().numWords(), np = bank().numPhrases();
    settings_.word = nw > 0 ? wrapIndex(settings_.word, nw) : 0;
    settings_.phrase = np > 0 ? wrapIndex(settings_.phrase, np) : 0;
    settings_.chirp = stepPercent(settings_.chirp, 0);
    settings_.change = stepPercent(settings_.change, 0);
    if (settings_.length < TuringRegister::kMinLength) settings_.length = TuringRegister::kMinLength;
    if (settings_.length > TuringRegister::kMaxLength) settings_.length = TuringRegister::kMaxLength;
    settings_.tune = clampTune(settings_.tune);
}

void Ui::turn(int detents) {
    if (detents == 0) return;
    if (screen_ == Screen::Main) {
        int& sel = selectsPhrase(settings_.mode) ? settings_.phrase : settings_.word;
        sel = wrapIndex(sel + detents, countFor(bank(), settings_.mode));
    } else if (editing_) {
        editItem(detents);
    } else {
        cursor_ += detents;
        cursor_ = cursor_ < 0 ? 0 : (cursor_ >= kNumItems ? kNumItems - 1 : cursor_);
    }
}

void Ui::push() {
    if (screen_ == Screen::Main) {
        screen_ = Screen::Menu;
        editing_ = false;
    } else {
        editing_ = !editing_;
    }
}

void Ui::back() {
    if (screen_ == Screen::Main) {
        settings_.mode = stepMode(settings_.mode, 1);
    } else if (editing_) {
        editing_ = false;
    } else {
        screen_ = Screen::Main;
    }
}

void Ui::editItem(int detents) {
    switch (cursor_) {
        case kItemBank:
            settings_.bank = wrapIndex(settings_.bank + detents, library_->count());
            clampSettings();  // keep the word and phrase in range
            break;
        case kItemMode: settings_.mode = stepMode(settings_.mode, detents); break;
        case kItemTrig: settings_.trigSkip = detents > 0; break;  // left = CUT, right = SKIP
        case kItemChirp: settings_.chirp = stepPercent(settings_.chirp, detents); break;
        case kItemChange: settings_.change = stepPercent(settings_.change, detents); break;
        case kItemLength: {
            int l = settings_.length + detents;
            l = l < TuringRegister::kMinLength ? TuringRegister::kMinLength : l;
            settings_.length = l > TuringRegister::kMaxLength ? TuringRegister::kMaxLength : l;
            break;
        }
        case kItemTune: settings_.tune = clampTune(settings_.tune + detents); break;
        default: break;
    }
}

void Ui::render(Framebuffer& fb, const UiStatus& status) const {
    fb.clear();
    if (screen_ == Screen::Menu) {
        renderMenu(fb);
    } else if (selectsPhrase(settings_.mode) && bank().numPhrases() > 0) {
        renderPhraseMode(fb, status);
    } else {
        renderWordMode(fb, status);
    }
}

// The selected word large, with its neighbours above and below so turning
// the encoder feels like scrolling a list.
void Ui::renderWordMode(Framebuffer& fb, const UiStatus& status) const {
    const Bank& b = bank();
    const int count = b.numWords();
    drawHeader(fb, "WORD", status.selected, count, status.cvOffset);
    if (count <= 0) return;
    const int sel = wrapIndex(status.selected, count);

    if (count > 1) {
        drawCentered(fb, 13, b.wordName(wrapIndex(sel - 1, count)));
        drawCentered(fb, 45, b.wordName(wrapIndex(sel + 1, count)));
    }
    const char* name = b.wordName(sel);
    if (Framebuffer::textWidth(name, 2) <= W) {
        drawCentered(fb, 24, name, 2);
    } else {
        drawCentered(fb, 28, name);
    }

    if (status.speaking && status.speakingWord >= 0 && status.speakingWord < count) {
        Text t;
        t.add("> ").add(b.wordName(status.speakingWord));
        fb.drawText(0, 56, t.str());
    }
}

// The selected phrase, word-wrapped. The word being spoken is inverted and
// the word the next TRIG speaks is underlined. Long phrases scroll.
void Ui::renderPhraseMode(Framebuffer& fb, const UiStatus& status) const {
    const Bank& b = bank();
    const int sel = wrapIndex(status.selected, b.numPhrases());
    const Phrase phrase = b.phrase(sel);
    int spoken = -1, next = 0;
    if (status.seqPhrase == sel) {
        spoken = status.speaking ? status.spokenPos : -1;
        next = status.nextPos;
    }
    // Status can lag a bank or phrase switch by a block: ignore stale positions.
    if (spoken >= phrase.length) spoken = -1;
    if (next >= phrase.length) next = 0;
    const Mode mode = settings_.mode;
    Text right;
    if (mode == Mode::Turing) {  // CHANGE in percent (after CV)
        right.add("C").add(percent(status.sel.change)).add("%");
    } else {                     // word position in the phrase
        int shown = spoken >= 0 ? spoken : next;
        if (shown < 0) shown = 0;
        right.add(shown + 1).add("/").add(phrase.length);
    }
    const char* title = mode == Mode::Scan ? "SCAN" : (mode == Mode::Turing ? "TUR" : "PHR");
    drawHeader(fb, title, sel, b.numPhrases(), status.cvOffset, right.str());
    if (mode == Mode::Turing) renderTuringLoop(fb, status);
    if (phrase.length <= 0) return;

    constexpr int kMaxWords = 128;
    constexpr int kTop = 13, kLineHeight = 10;
    const int kLines = mode == Mode::Turing ? 4 : 5;  // Turing: loop drawn on the bottom row
    int xs[kMaxWords] = {}, lines[kMaxWords] = {};
    // Long phrases: lay out a window of up to kMaxWords words around the
    // word in focus. Indices below are relative to `base`.
    const int focusAbs = spoken >= 0 ? spoken : (next >= 0 && next < phrase.length ? next : 0);
    int base = focusAbs - kMaxWords / 2;
    if (base > phrase.length - kMaxWords) base = phrase.length - kMaxWords;
    if (base < 0) base = 0;
    const int n = phrase.length - base < kMaxWords ? phrase.length - base : kMaxWords;
    // 1 px margins so the spoken word's inverted box isn't clipped.
    constexpr int kLeft = 1, kRight = W - 1;
    int x = kLeft, line = 0;
    for (int i = 0; i < n; ++i) {
        const int w = Framebuffer::textWidth(b.wordName(phrase.words[base + i]));
        if (x > kLeft && x + w > kRight) {
            x = kLeft;
            ++line;
        }
        xs[i] = x;
        lines[i] = line;
        x += w + Framebuffer::kAdvance;
    }

    const int focus = focusAbs - base;
    int first = lines[focus] - (kLines - 2);  // keep a line of context below
    if (first > lines[n - 1] - (kLines - 1)) first = lines[n - 1] - (kLines - 1);
    if (first < 0) first = 0;

    for (int i = 0; i < n; ++i) {
        const int l = lines[i] - first;
        if (l < 0 || l >= kLines) continue;
        const char* word = b.wordName(phrase.words[base + i]);
        const int y = kTop + l * kLineHeight;
        const int w = Framebuffer::textWidth(word);
        if (base + i == spoken) {
            fb.fillRect(xs[i] - 1, y - 1, w + 2, Framebuffer::kGlyphHeight + 2);
            fb.drawText(xs[i], y, word, 1, false);
        } else {
            fb.drawText(xs[i], y, word);
        }
        if (base + i == next && base + i != spoken) fb.hline(xs[i], y + Framebuffer::kGlyphHeight + 1, w);
    }

    // Scroll hints when lines are hidden.
    if (first > 0 || base > 0) fb.fillRect(W - 3, kTop, 3, 1);
    if (lines[n - 1] - first >= kLines || base + n < phrase.length) fb.fillRect(W - 3, kTop + kLines * kLineHeight - 3, 3, 1);
}

// The Turing loop on the bottom row: one cell per step, filled = 1. The cell
// at the left is the step the next trigger plays after a RESET.
void Ui::renderTuringLoop(Framebuffer& fb, const UiStatus& status) const {
    const int len = status.turingLength;
    constexpr int kY = 57, kCell = 7, kH = 6;
    const int x0 = (W - len * kCell) / 2;
    for (int i = 0; i < len; ++i) {
        const int x = x0 + i * kCell;
        if ((status.turingBits >> (len - 1 - i)) & 1)
            fb.fillRect(x, kY, kCell - 1, kH);
        else
            fb.hline(x, kY + kH - 1, kCell - 1);
    }
}

void Ui::renderMenu(Framebuffer& fb) const {
    Text title;  // the count shows there are more items than rows
    title.add("MENU ").add(cursor_ + 1).add("/").add(kNumItems);
    fb.drawText(0, 0, title.str());
    drawRight(fb, 0, editing_ ? "EDIT" : "");
    fb.hline(0, kHeaderRule, W);

    constexpr int kTop = 11, kRowHeight = 9, kRows = 6;  // six rows just fit
    int first = cursor_ - (kRows - 2);  // scroll, keeping a row in view below the cursor
    if (first > kNumItems - kRows) first = kNumItems - kRows;
    if (first < 0) first = 0;
    for (int i = first; i < first + kRows; ++i) {
        const char* label = "";
        Text value;
        switch (i) {
            case kItemBank: {
                label = "BANK";
                const char* name = bank().name();
                if (*name) {
                    char shown[bank::kMaxBankName + 1] = {};  // 15 chars fit beside the label
                    for (int k = 0; k < bank::kMaxBankName && name[k]; ++k) shown[k] = name[k];
                    value.add(shown);
                } else {
                    value.add("#").add(settings_.bank + 1);
                }
                break;
            }
            case kItemMode:
                label = "MODE";
                value.add(modeName(settings_.mode));
                break;
            case kItemTrig:
                label = "TRIG";
                value.add(settings_.trigSkip ? "SKIP" : "CUT");
                break;
            case kItemChange:
                label = "CHANGE";
                value.add(percent(settings_.change)).add("%");
                break;
            case kItemLength:
                label = "LENGTH";
                value.add(settings_.length);
                break;
            case kItemTune:
                label = "TUNE";
                value.add(settings_.tune > 0 ? "+" : "").add(settings_.tune).add(" CENTS");
                break;
            case kItemChirp:
                label = "CHIRP";
                value.add(percent(settings_.chirp)).add("%");
                break;
            default: break;
        }
        const int y = kTop + (i - first) * kRowHeight;
        const int vw = Framebuffer::textWidth(value.str());
        const int vx = W - 2 - vw;
        if (i == cursor_ && !editing_) {
            fb.fillRect(0, y - 1, W, Framebuffer::kGlyphHeight + 2);
            fb.drawText(2, y, label, 1, false);
            fb.drawText(vx, y, value.str(), 1, false);
        } else if (i == cursor_) {
            fb.drawText(2, y, label);
            fb.fillRect(vx - 2, y - 1, vw + 4, Framebuffer::kGlyphHeight + 2);
            fb.drawText(vx, y, value.str(), 1, false);
        } else {
            fb.drawText(2, y, label);
            fb.drawText(vx, y, value.str());
        }
    }
}

}  // namespace cvspeak
