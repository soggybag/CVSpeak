// Bank image tool (desktop). See dsp/include/cvspeak/bank.h for the format.
//
//   bank_tool make  DIR OUT.cvbank [--name NAME] [--say VOICE]
//                                       build a bank from a folder of WAVs (+ .uf2 beside it)
//   bank_tool pack  OUT.cvbank IN.cvbank...
//                                       put up to 16 banks in one library (+ .uf2 beside it);
//                                       the module's BANK menu switches between them
//   bank_tool source IN.cvbank WORDS.cpp PHRASES.cpp
//                                       turn a bank into the built-in one (`make builtin`)
//   bank_tool build OUT.cvbank          write the built-in vocabulary as a bank image
//   bank_tool info  FILE.cvbank         check a bank or library and list what's in it
//   bank_tool uf2   IN.cvbank OUT.uf2   wrap a bank or library for drag-and-drop onto the Pico 2
//   bank_tool render IN.cvbank OUTDIR   speak every word and phrase into WAVs, for listening
//   bank_tool script DIR [--missing]    the reading script: every word to record, in order
//   bank_tool split TAKE.wav DIR [--missing] [--from WORD] [--drop N,N] [--gap S] [--force]
//                                       cut a take (the script read aloud, a pause between
//                                       words) into <word>.wav files
//
// Recording a bank (banks/RECORDING.md): print the script, read it in one take
// with about a second between words, split the take, `make banks`, listen.
//
// A bank folder (see banks/README.md):
//   hello.wav, robot.wav, ...   one recording per word, named after the word.
//                               Any rate, PCM or float, mono or stereo.
//   words.txt   (optional)      word order, one per line: `word`, or
//                               `word = file.wav` for a differently named file,
//                               or `word = how to say it` (for --say).
//   phrases.txt (optional)      one phrase per line; punctuation is ignored.
// Word order (= the SEL CV note order): words.txt, then new words from
// phrases.txt in order of first use, then any other WAVs, alphabetically.
// --say VOICE speaks any word that has no WAV with macOS `say` (check the
// voice's licence before shipping it). --name sets the name the BANK menu
// shows (default: the folder name, upper case, up to 15 characters).
//
// To install a bank on the module: hold BOOTSEL, plug in USB, drag the .uf2
// onto the RP2350 drive. Only the bank region (flash 1 MB and up) is written;
// the firmware is untouched, and a firmware update leaves the bank alone.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "cvspeak/bank.h"
#include "cvspeak/lpc_encoder.h"
#include "cvspeak/lpc_format.h"
#include "cvspeak/uf2.h"
#include "cvspeak/voice.h"
#include "wav.h"

namespace fs = std::filesystem;

using namespace cvspeak;

namespace {

bool readFile(const char* path, std::vector<uint8_t>& out) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
    std::fclose(f);
    return true;
}

bool writeFile(const char* path, const std::vector<uint8_t>& data) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    return std::fclose(f) == 0 && ok;
}

// Writes OUT.uf2 next to OUT.cvbank, if it fits the module's flash.
int writeUf2Beside(const fs::path& outPath, const std::vector<uint8_t>& img) {
    if (img.size() > bank::kFlashRegionSize) {
        std::printf("too big for the module's %u KB bank region (VCV only)\n", bank::kFlashRegionSize / 1024);
        return 0;
    }
    fs::path uf2Path = outPath;
    uf2Path.replace_extension(".uf2");
    if (!writeFile(uf2Path.c_str(), makeUf2(img, bank::kXipAddress))) {
        std::fprintf(stderr, "can't write %s\n", uf2Path.c_str());
        return 1;
    }
    std::printf("%s: for the module (hold BOOTSEL, plug in, drag it onto RP2350)\n", uf2Path.c_str());
    return 0;
}

// ---- make: folder of WAVs -> bank ------------------------------------------

// Upper case, keeping letters, digits, apostrophes and # (for note names
// like C#).
std::string normalize(const std::string& token) {
    std::string out;
    for (char c : token) {
        const char u = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if ((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '\'' || u == '#') out += u;
    }
    return out;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

// Non-blank, non-comment lines with their line numbers.
std::vector<std::pair<int, std::string>> entries(const fs::path& path) {
    std::vector<std::pair<int, std::string>> out;
    std::ifstream in(path);
    std::string line;
    for (int n = 1; std::getline(in, line); ++n) {
        line = trim(line);
        if (!line.empty() && line[0] != '#') out.emplace_back(n, line);
    }
    return out;
}

bool endsWithWav(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s.size() > 4 && s.compare(s.size() - 4, 4, ".wav") == 0;
}

struct VocabWord {
    std::string name;    // normalized, as stored in the bank
    std::string spoken;  // text for --say
    fs::path wav;        // recording, if any
};

std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

// A bank folder's vocabulary: words.txt, then new words from phrases.txt,
// then other WAVs. Prints the problem and returns false on a bad folder.
struct Vocab {
    std::vector<VocabWord> words;
    std::map<std::string, int> index;
    std::vector<std::pair<std::string, std::vector<std::string>>> phrases;
};

bool loadVocab(const fs::path& dir, Vocab& out) {
    if (!fs::is_directory(dir)) {
        std::fprintf(stderr, "%s: not a folder\n", dir.c_str());
        return false;
    }
    std::vector<VocabWord>& vocab = out.words;
    std::map<std::string, int>& index = out.index;
    auto& phraseList = out.phrases;
    // WAVs in the folder, by normalized name.
    std::map<std::string, fs::path> wavs;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (!e.is_regular_file() || !endsWithWav(e.path().filename().string())) continue;
        const std::string key = normalize(e.path().stem().string());
        if (key.empty()) continue;
        if (wavs.count(key)) {
            std::fprintf(stderr, "%s and %s are the same word\n", wavs[key].filename().c_str(),
                         e.path().filename().c_str());
            return false;
        }
        wavs[key] = e.path();
    }

    auto add = [&](const std::string& name, const std::string& spoken, const fs::path& wav) {
        if (index.count(name)) return;
        index[name] = static_cast<int>(vocab.size());
        vocab.push_back({name, spoken, wav});
    };
    const fs::path wordsTxt = dir / "words.txt", phrasesTxt = dir / "phrases.txt";
    for (const auto& [n, text] : entries(wordsTxt)) {
        const size_t eq = text.find('=');
        const std::string left = trim(text.substr(0, eq));
        const std::string right = eq == std::string::npos ? "" : trim(text.substr(eq + 1));
        const std::string key = normalize(left);
        if (key.empty() || left.find_first_of(" \t") != std::string::npos) {
            std::fprintf(stderr, "words.txt:%d: one word per line (use `word = file.wav` or `word = spoken text`)\n", n);
            return false;
        }
        fs::path wav = wavs.count(key) ? wavs[key] : fs::path();
        std::string spoken = left;
        if (endsWithWav(right)) {
            wav = dir / right;
            if (!fs::exists(wav)) {
                std::fprintf(stderr, "words.txt:%d: %s not found\n", n, right.c_str());
                return false;
            }
        } else if (!right.empty()) {
            spoken = right;
        }
        add(key, spoken, wav);
    }
    for (const auto& [n, text] : entries(phrasesTxt)) {
        std::vector<std::string> tokens;
        std::string tok, joined;
        for (size_t i = 0; i <= text.size(); ++i) {
            if (i == text.size() || std::isspace(static_cast<unsigned char>(text[i]))) {
                const std::string t = normalize(tok);
                tok.clear();
                if (t.empty()) continue;
                tokens.push_back(t);
                joined += (joined.empty() ? "" : " ") + t;
            } else {
                tok += text[i];
            }
        }
        if (tokens.empty()) continue;
        if (tokens.size() > 65535) {
            std::fprintf(stderr, "phrases.txt:%d: phrase too long\n", n);
            return false;
        }
        for (const std::string& t : tokens) {
            std::string spoken = t;
            for (char& c : spoken) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            add(t, spoken, wavs.count(t) ? wavs[t] : fs::path());
        }
        phraseList.emplace_back(joined, tokens);
    }
    // Other WAVs (map order = alphabetical), except files words.txt already gave a word.
    std::set<fs::path> used;
    for (const VocabWord& w : vocab) used.insert(w.wav);
    for (const auto& [key, path] : wavs)
        if (!used.count(path)) add(key, key, path);

    if (vocab.empty()) {
        std::fprintf(stderr, "%s: no WAVs and no words.txt\n", dir.c_str());
        return false;
    }
    if (vocab.size() > static_cast<size_t>(bank::kMaxWords)) {
        std::fprintf(stderr, "%zu words: the most a bank holds is %d\n", vocab.size(), bank::kMaxWords);
        return false;
    }
    std::vector<std::string> tooLong;
    for (const VocabWord& w : vocab)
        if (w.name.size() > static_cast<size_t>(bank::kMaxNameLength)) tooLong.push_back(w.name);
    if (!tooLong.empty()) {
        for (const std::string& n : tooLong) std::fprintf(stderr, "name too long (max %d): %s\n", bank::kMaxNameLength, n.c_str());
        return false;
    }
    return true;
}

int makeBank(const fs::path& dir, const fs::path& outPath, const char* sayVoice, std::string bankName) {
    Vocab v;
    if (!loadVocab(dir, v)) return 1;
    std::vector<VocabWord>& vocab = v.words;
    std::map<std::string, int>& index = v.index;
    auto& phraseList = v.phrases;
    std::vector<std::string> missing;
    for (const VocabWord& w : vocab)
        if (w.wav.empty()) missing.push_back(w.name);
    fs::path sayDir;
    if (!missing.empty() && !sayVoice) {
        std::fprintf(stderr, "no recording for %zu word%s:", missing.size(), missing.size() == 1 ? "" : "s");
        for (const std::string& m : missing) std::fprintf(stderr, " %s", m.c_str());
        std::fprintf(stderr, "\nadd <word>.wav files to %s, or use --say VOICE (macOS)\n", dir.c_str());
        return 1;
    }
    if (!missing.empty()) {
        sayDir = fs::temp_directory_path() / "cvspeak-say";
        fs::create_directories(sayDir);
    }

    // Encode.
    std::vector<EncodedWord> encoded(vocab.size());
    size_t lpcBytes = 0;
    int warnings = 0;
    for (size_t i = 0; i < vocab.size(); ++i) {
        VocabWord& w = vocab[i];
        if (w.wav.empty()) {
            w.wav = sayDir / (w.name + ".wav");
            const std::string cmd = "say -v " + shellQuote(sayVoice) + " -r 150 -o " + shellQuote(w.wav.string()) +
                                    " --file-format=WAVE --data-format=LEI16@8000 " + shellQuote(w.spoken);
            if (std::system(cmd.c_str()) != 0) {
                std::fprintf(stderr, "%s: `say` failed (is \"%s\" an installed voice? `say -v ?` lists them)\n",
                             w.name.c_str(), sayVoice);
                return 1;
            }
        }
        std::vector<float> samples;
        int rate = 0;
        const char* err = nullptr;
        if (!tools::readWav(w.wav.c_str(), samples, rate, &err)) {
            std::fprintf(stderr, "%s: %s\n", w.wav.c_str(), err ? err : "unreadable");
            return 1;
        }
        float peak = 0.f;
        for (float v : samples) peak = std::max(peak, std::fabs(v));
        const float seconds = static_cast<float>(samples.size()) / static_cast<float>(rate);
        encoded[i] = encodeWord(resampleTo8k(samples, rate));
        const EncodedWord& e = encoded[i];
        lpcBytes += e.bytes.size();

        std::string note;
        if (peak >= 0.999f) note += "  CLIPPED: record quieter";
        if (peak < 0.02f) note += "  very quiet: check the level";
        if (e.frames == 0) note += "  SILENT: nothing above the noise floor";
        if (e.frames > 160) note += "  long (over 4 s): trim the silence?";
        if (!note.empty()) ++warnings;
        std::printf("%4zu  %-16s %5.2f s @ %5d Hz -> %3d frames %4zu bytes%s\n", i, w.name.c_str(),
                    static_cast<double>(seconds), rate, e.frames, e.bytes.size(), note.c_str());
        if (e.frames == 0) return 1;
    }

    std::vector<LpcWord> words(vocab.size());
    for (size_t i = 0; i < vocab.size(); ++i) {
        words[i].name = vocab[i].name.c_str();
        words[i].data = encoded[i].bytes.data();
        words[i].bytes = static_cast<uint16_t>(encoded[i].bytes.size());
        words[i].frames = static_cast<uint16_t>(encoded[i].frames);
        words[i].medianPeriod = encoded[i].medianPeriod;
    }
    std::vector<std::vector<uint16_t>> lists;
    std::vector<Phrase> phrases;
    lists.reserve(phraseList.size());
    for (const auto& [text, tokens] : phraseList) {
        std::vector<uint16_t> ids;
        for (const std::string& t : tokens) ids.push_back(static_cast<uint16_t>(index[t]));
        lists.push_back(std::move(ids));
    }
    for (size_t i = 0; i < phraseList.size(); ++i)
        phrases.push_back({phraseList[i].first.c_str(), lists[i].data(), static_cast<uint16_t>(lists[i].size())});

    if (bankName.empty()) {
        fs::path d = fs::absolute(dir).lexically_normal();
        if (d.filename().empty()) d = d.parent_path();  // "banks/core/"
        for (char c : d.filename().string()) {
            const char u = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            bankName += (u == '_' || u == '-') ? ' ' : u;
        }
    }
    if (bankName.size() > static_cast<size_t>(bank::kMaxBankName)) bankName.resize(bank::kMaxBankName);
    const std::vector<uint8_t> img = writeBank(Bank::fromArrays(words.data(), static_cast<int>(words.size()),
                                                                phrases.data(), static_cast<int>(phrases.size())),
                                               bankName.c_str());
    if (img.empty()) {
        std::fprintf(stderr, "couldn't build the bank (a word over 65535 bytes?)\n");
        return 1;
    }
    if (!writeFile(outPath.c_str(), img)) {
        std::fprintf(stderr, "can't write %s\n", outPath.c_str());
        return 1;
    }
    std::printf("\n%s: bank \"%s\", %zu words, %zu phrases, %zu bytes (%zu of LPC data)%s\n", outPath.c_str(),
                bankName.c_str(), words.size(),
                phrases.size(), img.size(), lpcBytes,
                warnings ? "; see the notes above" : "");
    if (!missing.empty())
        std::printf("%zu of %zu words spoken by `say`, not recorded: a draft, not for a product you sell\n",
                    missing.size(), words.size());
    return writeUf2Beside(outPath, img);
}

// ---- source: a bank as the built-in vocabulary ---------------------------------

// Names and phrases need no escaping: normalize() leaves only A-Z 0-9 ' # and spaces.
int writeSource(const Bank& b, const char* wordsPath, const char* phrasesPath) {
    const char* const head = "// GENERATED by `make builtin` from banks/core. Do not edit.\n"
                             "#include \"cvspeak/word_bank.h\"\n\nnamespace cvspeak {\n\nnamespace {\n";
    FILE* f = std::fopen(wordsPath, "w");
    if (!f) {
        std::fprintf(stderr, "can't write %s\n", wordsPath);
        return 1;
    }
    std::fputs(head, f);
    for (int w = 0; w < b.numWords(); ++w) {
        const LpcWord word = b.word(w);
        std::fprintf(f, "\n// %s: %d frames, %d bytes\nconst uint8_t kWord%d[] = {", word.name, word.frames, word.bytes, w);
        for (int i = 0; i < word.bytes; ++i) std::fprintf(f, "%s0x%02x,", i % 16 ? " " : "\n    ", word.data[i]);
        std::fprintf(f, "\n};\n");
    }
    std::fprintf(f, "\n}  // namespace\n\nconst LpcWord kWords[] = {\n");
    for (int w = 0; w < b.numWords(); ++w) {
        const LpcWord word = b.word(w);
        std::fprintf(f, "    {\"%s\", kWord%d, sizeof(kWord%d), %d, %#.9gf},\n", word.name, w, w, word.frames,
                     static_cast<double>(word.medianPeriod));
    }
    std::fprintf(f, "};\n\nconst int kNumWords = %d;\n\n}  // namespace cvspeak\n", b.numWords());
    if (std::fclose(f) != 0) return 1;

    f = std::fopen(phrasesPath, "w");
    if (!f) {
        std::fprintf(stderr, "can't write %s\n", phrasesPath);
        return 1;
    }
    std::fputs(head, f);
    for (int p = 0; p < b.numPhrases(); ++p) {
        const Phrase ph = b.phrase(p);
        std::fprintf(f, "const uint16_t kPhrase%d[] = {", p);
        for (int i = 0; i < ph.length; ++i) std::fprintf(f, "%s%d", i ? ", " : "", ph.words[i]);
        std::fprintf(f, "};  // %s\n", ph.text);
    }
    std::fprintf(f, "\n}  // namespace\n\nconst Phrase kPhrases[] = {\n");
    for (int p = 0; p < b.numPhrases(); ++p)
        std::fprintf(f, "    {\"%s\", kPhrase%d, %d},\n", b.phrase(p).text, p, b.phrase(p).length);
    std::fprintf(f, "};\n\nconst int kNumPhrases = %d;\n\n}  // namespace cvspeak\n", b.numPhrases());
    return std::fclose(f) == 0 ? 0 : 1;
}

// ---- render: audition a bank -------------------------------------------------

// Speaks words through the Voice at the module's defaults (Pitch C3,
// Intonation 100%, Chirp 50%, Speed 1, no Formant or Bend).
struct Speaker {
    static constexpr int kRate = 48000, kBlock = 32;
    Voice voice;
    explicit Speaker(const Bank* b) {
        voice.setSampleRate(kRate);
        voice.setBank(b);
    }
    // One trigger, rendered until the word ends; returns false if nothing spoke.
    bool speak(VoiceInputs in, std::vector<float>& out) {
        in.trig = true;
        VoiceOutputs outs;
        float block[kBlock];
        for (int guard = 0; guard < kRate * 20 / kBlock; ++guard) {
            voice.process(in, block, kBlock, outs);
            in.trig = in.reset = false;
            out.insert(out.end(), block, block + kBlock);
            if (outs.eow || !voice.speaking()) return true;
        }
        return false;
    }
    void gap(std::vector<float>& out, float seconds) { out.insert(out.end(), static_cast<size_t>(seconds * kRate), 0.f); }
};

std::string fileSafe(const std::string& s) {
    std::string out;
    for (char c : s) out += (std::isalnum(static_cast<unsigned char>(c)) || c == '#' || c == '-') ? c : '_';
    return out;
}

int renderLibrary(const char* path, const fs::path& outDir) {
    std::vector<uint8_t> data;
    if (!readFile(path, data)) {
        std::fprintf(stderr, "can't read %s\n", path);
        return 1;
    }
    BankLibrary lib;
    const BankStatus st = lib.addImage(data.data(), data.size());
    if (st != BankStatus::Ok) {
        std::fprintf(stderr, "%s: %s\n", path, bankStatusName(st));
        return 1;
    }
    for (int k = 0; k < lib.count(); ++k) {
        const Bank& b = lib[k];
        char dirName[64];
        std::snprintf(dirName, sizeof dirName, "%d %s", k + 1, *b.name() ? b.name() : "UNNAMED");
        const fs::path dir = outDir / fileSafe(dirName);
        fs::create_directories(dir / "words");
        fs::create_directories(dir / "phrases");

        // Every word on its own, and all of them in one file with gaps.
        std::vector<float> all;
        for (int i = 0; i < b.numWords(); ++i) {
            Speaker sp(&b);
            std::vector<float> one;
            VoiceInputs in;
            in.mode = Mode::Word;
            in.word = i;
            sp.speak(in, one);
            char name[80];
            std::snprintf(name, sizeof name, "%03d %s", i, b.wordName(i));
            tools::writeWav16((dir / "words" / (fileSafe(name) + ".wav")).c_str(), one, Speaker::kRate);
            all.insert(all.end(), one.begin(), one.end());
            sp.gap(all, 0.35f);
        }
        tools::writeWav16((dir / "all words.wav").c_str(), all, Speaker::kRate);

        // Every phrase, word after word as EOW -> TRIG would play it.
        for (int p = 0; p < b.numPhrases(); ++p) {
            Speaker sp(&b);
            std::vector<float> audio;
            VoiceInputs in;
            in.mode = Mode::Phrase;
            in.phrase = p;
            for (int w = 0; w < b.phrase(p).length; ++w) {
                sp.speak(in, audio);
                sp.gap(audio, 0.06f);
            }
            char name[64];
            std::snprintf(name, sizeof name, "%02d %.40s", p, b.phrase(p).text);  // number + opening words
            tools::writeWav16((dir / "phrases" / (fileSafe(name) + ".wav")).c_str(), audio, Speaker::kRate);
        }
        std::printf("%s: %d words, %d phrases\n", dir.c_str(), b.numWords(), b.numPhrases());
    }
    return 0;
}

// ---- script and split: recording a bank ----------------------------------------

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The words a take covers: all of them, or only those without a recording,
// optionally starting from a given word.
bool takeWords(const Vocab& v, bool missingOnly, const std::string& from, std::vector<const VocabWord*>& out) {
    for (const VocabWord& w : v.words)
        if (!missingOnly || w.wav.empty()) out.push_back(&w);
    if (!from.empty()) {
        const std::string key = normalize(from);
        auto it = std::find_if(out.begin(), out.end(), [&](const VocabWord* w) { return w->name == key; });
        if (it == out.end()) {
            std::fprintf(stderr, "--from %s: not in the %s list\n", from.c_str(), missingOnly ? "missing" : "word");
            return false;
        }
        out.erase(out.begin(), it);
    }
    return true;
}

int printScript(const fs::path& dir, bool missingOnly, const std::string& from) {
    Vocab v;
    if (!loadVocab(dir, v)) return 1;
    std::vector<const VocabWord*> words;
    if (!takeWords(v, missingOnly, from, words)) return 1;
    int recorded = 0;
    for (const VocabWord& w : v.words) recorded += !w.wav.empty();
    fs::path d = fs::absolute(dir).lexically_normal();
    if (d.filename().empty()) d = d.parent_path();
    std::printf("Reading script: %s, %zu words to read (%d of %zu recorded so far)\n", d.filename().c_str(),
                words.size(), recorded, v.words.size());
    std::printf("Say each word on its own, about a second apart, same voice and pace.\n");
    std::printf("Flubbed one? Say it again and drop the bad take when splitting (--drop).\n\n");
    for (size_t i = 0; i < words.size(); ++i) {
        const VocabWord& w = *words[i];
        std::string hint;
        if (normalize(w.spoken) != w.name) hint = "   (" + w.spoken + ")";
        std::printf("%4zu  %-16s%s%s\n", i + 1, w.name.c_str(), w.wav.empty() || missingOnly ? "" : "  [recorded]",
                    hint.c_str());
        if ((i + 1) % 12 == 0 && i + 1 < words.size()) std::printf("\n");  // a breath every octave
    }
    return 0;
}

struct Segment {
    size_t start, end;  // samples
};

// Finds the words in a take: stretches louder than the background, with
// short gaps (stop consonants, as in TRIGGER) merged and clicks dropped.
std::vector<Segment> findWords(const std::vector<float>& x, int rate, float minGap) {
    const size_t hop = static_cast<size_t>(rate / 100);  // 10 ms
    const size_t n = x.size() / hop;
    std::vector<float> db(n);
    for (size_t i = 0; i < n; ++i) {
        double sum = 0;
        for (size_t k = 0; k < hop; ++k) sum += static_cast<double>(x[i * hop + k]) * static_cast<double>(x[i * hop + k]);
        db[i] = static_cast<float>(10.0 * std::log10(sum / static_cast<double>(hop) + 1e-12));
    }
    std::vector<float> sorted(db);
    std::sort(sorted.begin(), sorted.end());
    const float floor = sorted.empty() ? -120.f : sorted[sorted.size() / 10];
    const float loud = sorted.empty() ? 0.f : sorted[sorted.size() * 95 / 100];
    const float threshold = std::max(floor + 12.f, loud - 40.f);

    std::vector<Segment> raw;
    for (size_t i = 0; i < n;) {
        if (db[i] <= threshold) { ++i; continue; }
        size_t j = i;
        while (j < n && db[j] > threshold) ++j;
        raw.push_back({i, j});
        i = j;
    }
    const size_t gapFrames = static_cast<size_t>(minGap * 100.f);
    std::vector<Segment> merged;
    for (const Segment& r : raw) {
        if (!merged.empty() && r.start - merged.back().end < gapFrames) merged.back().end = r.end;
        else merged.push_back(r);
    }
    std::vector<Segment> words;
    for (const Segment& m : merged)
        if (m.end - m.start >= 8) words.push_back(m);  // 80 ms: shorter is a click or a breath
    // Frames to samples, with room for soft starts and endings (never past
    // halfway to the neighbouring word).
    std::vector<Segment> out;
    for (size_t i = 0; i < words.size(); ++i) {
        size_t a = words[i].start > 5 ? words[i].start - 5 : 0;      // 50 ms before
        size_t b = words[i].end + 12;                                 // 120 ms after
        if (i > 0) a = std::max(a, (words[i - 1].end + words[i].start) / 2);
        if (i + 1 < words.size()) b = std::min(b, (words[i].end + words[i + 1].start) / 2);
        out.push_back({a * hop, std::min(b * hop, x.size())});
    }
    return out;
}

std::string clock(size_t sample, int rate) {
    const double t = static_cast<double>(sample) / rate;
    char buf[16];
    std::snprintf(buf, sizeof buf, "%d:%04.1f", static_cast<int>(t / 60), std::fmod(t, 60.0));
    return buf;
}

int splitTake(const fs::path& take, const fs::path& dir, bool missingOnly, const std::string& from,
              const std::set<int>& drop, float minGap, bool force) {
    Vocab v;
    if (!loadVocab(dir, v)) return 1;
    std::vector<const VocabWord*> words;
    if (!takeWords(v, missingOnly, from, words)) return 1;
    std::vector<float> x;
    int rate = 0;
    const char* err = nullptr;
    if (!tools::readWav(take.c_str(), x, rate, &err)) {
        std::fprintf(stderr, "%s: %s\n", take.c_str(), err ? err : "unreadable");
        return 1;
    }
    std::vector<Segment> found = findWords(x, rate, minGap), segs;
    for (size_t i = 0; i < found.size(); ++i)
        if (!drop.count(static_cast<int>(i + 1))) segs.push_back(found[i]);

    auto table = [&](bool showWords) {
        size_t k = 0;
        for (size_t i = 0; i < found.size(); ++i) {
            const bool dropped = drop.count(static_cast<int>(i + 1)) > 0;
            const char* word = dropped ? "(dropped)" : (showWords && k < words.size() ? words[k]->name.c_str() : "?");
            if (!dropped) ++k;
            std::printf("  %3zu  at %s  %4.2f s  %s\n", i + 1, clock(found[i].start, rate).c_str(),
                        static_cast<double>(found[i].end - found[i].start) / rate, word);
        }
    };

    const fs::path check = dir / "split-check";
    if (segs.size() != words.size()) {
        std::printf("Found %zu words in the take (%zu dropped), but the script has %zu.\n\n", segs.size(),
                    found.size() - segs.size(), words.size());
        table(true);
        fs::remove_all(check);
        fs::create_directories(check);
        for (size_t i = 0; i < found.size(); ++i) {
            char name[16];
            std::snprintf(name, sizeof name, "%03zu.wav", i + 1);
            tools::writeWav16((check / name).c_str(),
                              std::vector<float>(x.begin() + static_cast<long>(found[i].start),
                                                 x.begin() + static_cast<long>(found[i].end)), rate);
        }
        std::printf("\nNothing written. Each piece is in %s/ to listen to. Then:\n", check.c_str());
        std::printf("  - a flubbed or extra take: --drop with its number (e.g. --drop 7,12)\n");
        std::printf("  - one word split in two (a long pause inside it): a larger --gap (now %.2f s)\n",
                    static_cast<double>(minGap));
        std::printf("  - two words run together: a smaller --gap, or re-record with longer pauses\n");
        std::printf("  - a partial take: --from WORD (where it starts) or --missing\n");
        return 1;
    }

    std::vector<std::string> clash;
    for (const VocabWord* w : words) {
        const fs::path out = dir / (lower(w->name) + ".wav");
        if (fs::exists(out) && !force) clash.push_back(out.filename().string());
    }
    if (!clash.empty()) {
        std::fprintf(stderr, "%zu recording%s already there (--force replaces them, --missing skips recorded words):",
                     clash.size(), clash.size() == 1 ? "" : "s");
        for (const std::string& c : clash) std::fprintf(stderr, " %s", c.c_str());
        std::fprintf(stderr, "\n");
        return 1;
    }
    for (size_t i = 0; i < words.size(); ++i) {
        const VocabWord& w = *words[i];
        const fs::path out = dir / (lower(w.name) + ".wav");
        tools::writeWav16(out.c_str(),
                          std::vector<float>(x.begin() + static_cast<long>(segs[i].start),
                                             x.begin() + static_cast<long>(segs[i].end)), rate);
        if (!w.wav.empty() && normalize(w.wav.stem().string()) != w.name)
            std::printf("note: words.txt points %s at %s, so the new %s is ignored until that line changes\n",
                        w.name.c_str(), w.wav.filename().c_str(), out.filename().c_str());
    }
    fs::remove_all(check);
    table(true);
    std::printf("\nWrote %zu recordings to %s. Next: make banks, then make listen.\n", words.size(), dir.c_str());
    return 0;
}

int usage() {
    std::fprintf(stderr,
                 "usage: bank_tool make DIR OUT.cvbank [--name NAME] [--say VOICE]\n"
                 "       bank_tool pack OUT.cvbank IN.cvbank...\n"
                 "       bank_tool build OUT.cvbank\n"
                 "       bank_tool info FILE.cvbank\n"
                 "       bank_tool uf2 IN.cvbank OUT.uf2\n"
                 "       bank_tool render IN.cvbank OUTDIR\n"
                 "       bank_tool script DIR [--missing] [--from WORD]\n"
                 "       bank_tool split TAKE.wav DIR [--missing] [--from WORD] [--drop N,N] [--gap S] [--force]\n");
    return 2;
}

// Reads a bank or library file into `data` and `lib`.
int openOrComplain(const char* path, std::vector<uint8_t>& data, BankLibrary& lib, uint32_t* size = nullptr) {
    if (!readFile(path, data)) {
        std::fprintf(stderr, "can't read %s\n", path);
        return 1;
    }
    int skipped = 0;
    const BankStatus st = lib.addImage(data.data(), data.size(), &skipped);
    if (st != BankStatus::Ok) {
        std::fprintf(stderr, "%s: %s\n", path, bankStatusName(st));
        return 1;
    }
    if (skipped) {
        std::fprintf(stderr, "%s: %d damaged bank%s\n", path, skipped, skipped == 1 ? "" : "s");
        return 1;
    }
    if (size) {
        // Bytes the image itself uses (a library's size field, or the bank's).
        *size = std::memcmp(data.data(), bank::kLibraryMagic, 4) == 0
                    ? static_cast<uint32_t>(data[8] | (data[9] << 8) | (data[10] << 16) | (data[11] << 24))
                    : static_cast<uint32_t>(lib[0].imageSize());
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string cmd = argv[1];

    if (cmd == "make" && argc >= 4) {
        const char* say = nullptr;
        std::string name;
        for (int i = 4; i < argc; ++i) {
            if (std::strcmp(argv[i], "--say") == 0 && i + 1 < argc) {
                say = argv[++i];
            } else if (std::strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
                name = argv[++i];
                for (char& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                if (name.size() > static_cast<size_t>(bank::kMaxBankName)) {
                    std::fprintf(stderr, "--name: up to %d characters\n", bank::kMaxBankName);
                    return 2;
                }
            } else {
                return usage();
            }
        }
        return makeBank(argv[2], argv[3], say, name);
    }

    if (cmd == "pack" && argc >= 4) {
        std::vector<std::vector<uint8_t>> banks;
        for (int i = 3; i < argc; ++i) {
            std::vector<uint8_t> data;
            Bank b;
            if (!readFile(argv[i], data)) {
                std::fprintf(stderr, "can't read %s\n", argv[i]);
                return 1;
            }
            const BankStatus st = Bank::open(data.data(), data.size(), b);
            if (st != BankStatus::Ok) {
                std::fprintf(stderr, "%s: %s (pack takes single banks, not libraries)\n", argv[i], bankStatusName(st));
                return 1;
            }
            std::printf("  %2zu  %-15s %6d words %5d phrases %8zu bytes\n", banks.size() + 1, b.name(),
                        b.numWords(), b.numPhrases(), b.imageSize());
            banks.push_back(std::move(data));
        }
        if (banks.size() > static_cast<size_t>(bank::kMaxBanks)) {
            std::fprintf(stderr, "%zu banks: a library holds up to %d\n", banks.size(), bank::kMaxBanks);
            return 1;
        }
        const std::vector<uint8_t> lib = writeLibrary(banks);
        if (lib.empty() || !writeFile(argv[2], lib)) {
            std::fprintf(stderr, "can't write %s\n", argv[2]);
            return 1;
        }
        std::printf("%s: %zu banks, %zu bytes (%.1f%% of the module's %u KB)\n", argv[2], banks.size(), lib.size(),
                    100.0 * static_cast<double>(lib.size()) / bank::kFlashRegionSize, bank::kFlashRegionSize / 1024);
        return writeUf2Beside(argv[2], lib);
    }

    if (cmd == "render" && argc == 4) return renderLibrary(argv[2], argv[3]);

    if (cmd == "script" || cmd == "split") {
        const bool split = cmd == "split";
        const int first = split ? 4 : 3;
        if (argc < first) return usage();
        bool missing = false, force = false;
        std::string from;
        std::set<int> drop;
        float gap = 0.3f;
        for (int i = first; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--missing") missing = true;
            else if (a == "--from" && i + 1 < argc) from = argv[++i];
            else if (split && a == "--force") force = true;
            else if (split && a == "--gap" && i + 1 < argc) gap = std::strtof(argv[++i], nullptr);
            else if (split && a == "--drop" && i + 1 < argc) {
                std::string list = argv[++i];
                for (size_t p = 0; p < list.size();) {
                    const size_t q = list.find(',', p);
                    drop.insert(std::atoi(list.substr(p, q - p).c_str()));
                    p = q == std::string::npos ? list.size() : q + 1;
                }
            } else return usage();
        }
        if (gap < 0.05f || gap > 3.f) {
            std::fprintf(stderr, "--gap: 0.05 to 3 seconds\n");
            return 2;
        }
        return split ? splitTake(argv[2], argv[3], missing, from, drop, gap, force) : printScript(argv[2], missing, from);
    }

    if (cmd == "source" && argc == 5) {
        std::vector<uint8_t> data;
        BankLibrary lib;
        uint32_t size = 0;
        if (int r = openOrComplain(argv[2], data, lib, &size)) return r;
        if (lib.count() != 1 || lib[0].numPhrases() == 0) {
            std::fprintf(stderr, "the built-in bank needs one bank with at least one phrase\n");
            return 1;
        }
        return writeSource(lib[0], argv[3], argv[4]);
    }

    if (cmd == "build" && argc == 3) {
        const std::vector<uint8_t> img = writeBank(Bank::builtin(), Bank::builtin().name());
        if (img.empty() || !writeFile(argv[2], img)) {
            std::fprintf(stderr, "can't write %s\n", argv[2]);
            return 1;
        }
        std::printf("%s: %d words, %d phrases, %zu bytes\n", argv[2], Bank::builtin().numWords(),
                    Bank::builtin().numPhrases(), img.size());
        return 0;
    }

    if (cmd == "info" && argc == 3) {
        std::vector<uint8_t> data;
        BankLibrary lib;
        uint32_t size = 0;
        if (int r = openOrComplain(argv[2], data, lib, &size)) return r;
        std::printf("%s: ok, %d bank%s, %u bytes (%.1f%% of the module's %u KB bank region)\n", argv[2], lib.count(),
                    lib.count() == 1 ? "" : "s", size, 100.0 * size / bank::kFlashRegionSize,
                    bank::kFlashRegionSize / 1024);
        for (int k = 0; k < lib.count(); ++k) {
            const Bank& b = lib[k];
            size_t lpcBytes = 0;
            for (int i = 0; i < b.numWords(); ++i) lpcBytes += b.word(i).bytes;
            std::printf("\n== bank %d \"%s\": %d words, %d phrases, %zu bytes (%zu of LPC data, %.0f bytes/word)\n",
                        k + 1, b.name(), b.numWords(), b.numPhrases(), b.imageSize(), lpcBytes,
                        static_cast<double>(b.imageSize()) / b.numWords());
            std::printf("words:\n");
            for (int i = 0; i < b.numWords(); ++i) {
                const LpcWord w = b.word(i);
                std::printf("  %4d  %-16s %3u frames %4u bytes\n", i, w.name, w.frames, w.bytes);
            }
            std::printf("phrases:\n");
            for (int i = 0; i < b.numPhrases(); ++i) std::printf("  %4d  %s\n", i, b.phrase(i).text);
        }
        return 0;
    }

    if (cmd == "uf2" && argc == 4) {
        std::vector<uint8_t> data;
        BankLibrary lib;
        uint32_t size = 0;
        if (int r = openOrComplain(argv[2], data, lib, &size)) return r;
        if (size > bank::kFlashRegionSize) {
            std::fprintf(stderr, "%s: %u bytes, larger than the %u byte bank region\n", argv[2], size,
                         bank::kFlashRegionSize);
            return 1;
        }
        data.resize(size);
        const std::vector<uint8_t> uf2 = makeUf2(data, bank::kXipAddress);
        if (!writeFile(argv[3], uf2)) {
            std::fprintf(stderr, "can't write %s\n", argv[3]);
            return 1;
        }
        std::printf("%s: %zu blocks at 0x%08X\n", argv[3], uf2.size() / 512, bank::kXipAddress);
        return 0;
    }

    return usage();
}
