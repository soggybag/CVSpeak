// Bank image tool (desktop). See dsp/include/cvspeak/bank.h for the format.
//
//   bank_tool make  DIR OUT.cvbank [--name NAME] [--say VOICE]
//                                       build a bank from a folder of WAVs (+ .uf2 beside it)
//   bank_tool pack  OUT.cvbank IN.cvbank...
//                                       put up to 16 banks in one library (+ .uf2 beside it);
//                                       the module's BANK menu switches between them
//   bank_tool build OUT.cvbank          write the built-in vocabulary as a bank image
//   bank_tool info  FILE.cvbank         check a bank or library and list what's in it
//   bank_tool uf2   IN.cvbank OUT.uf2   wrap a bank or library for drag-and-drop onto the Pico 2
//   bank_tool render IN.cvbank OUTDIR   speak every word and phrase into WAVs, for listening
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

// UF2: 512-byte blocks, 256 data bytes each. The ABSOLUTE family tells the
// RP2350 boot ROM to write each block at its own address without treating
// the download as a program image, so the firmware keeps booting.
constexpr uint32_t kUf2Magic0 = 0x0A324655, kUf2Magic1 = 0x9E5D5157, kUf2MagicEnd = 0x0AB16F30;
constexpr uint32_t kUf2FlagFamily = 0x00002000;
constexpr uint32_t kAbsoluteFamily = 0xe48bff57;

std::vector<uint8_t> makeUf2(const std::vector<uint8_t>& data, uint32_t address) {
    const uint32_t blocks = static_cast<uint32_t>((data.size() + 255) / 256);
    std::vector<uint8_t> out(blocks * 512, 0);
    auto put = [&out](size_t at, uint32_t v) {
        for (int i = 0; i < 4; ++i) out[at + i] = static_cast<uint8_t>(v >> (8 * i));
    };
    for (uint32_t b = 0; b < blocks; ++b) {
        const size_t at = b * 512;
        put(at + 0, kUf2Magic0);
        put(at + 4, kUf2Magic1);
        put(at + 8, kUf2FlagFamily);
        put(at + 12, address + b * 256);
        put(at + 16, 256);
        put(at + 20, b);
        put(at + 24, blocks);
        put(at + 28, kAbsoluteFamily);
        const size_t n = data.size() - b * 256 < 256 ? data.size() - b * 256 : 256;
        std::memcpy(out.data() + at + 32, data.data() + b * 256, n);
        // Pad the last block with 0xFF (erased flash) rather than zeros.
        if (n < 256) std::memset(out.data() + at + 32 + n, 0xFF, 256 - n);
        put(at + 508, kUf2MagicEnd);
    }
    return out;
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
// like C#; make_phrases.py, for the built-in bank, drops #).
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

int makeBank(const fs::path& dir, const fs::path& outPath, const char* sayVoice, std::string bankName) {
    if (!fs::is_directory(dir)) {
        std::fprintf(stderr, "%s: not a folder\n", dir.c_str());
        return 1;
    }
    // WAVs in the folder, by normalized name.
    std::map<std::string, fs::path> wavs;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (!e.is_regular_file() || !endsWithWav(e.path().filename().string())) continue;
        const std::string key = normalize(e.path().stem().string());
        if (key.empty()) continue;
        if (wavs.count(key)) {
            std::fprintf(stderr, "%s and %s are the same word\n", wavs[key].filename().c_str(),
                         e.path().filename().c_str());
            return 1;
        }
        wavs[key] = e.path();
    }

    std::vector<VocabWord> vocab;
    std::map<std::string, int> index;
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
            return 1;
        }
        fs::path wav = wavs.count(key) ? wavs[key] : fs::path();
        std::string spoken = left;
        if (endsWithWav(right)) {
            wav = dir / right;
            if (!fs::exists(wav)) {
                std::fprintf(stderr, "words.txt:%d: %s not found\n", n, right.c_str());
                return 1;
            }
        } else if (!right.empty()) {
            spoken = right;
        }
        add(key, spoken, wav);
    }
    std::vector<std::pair<std::string, std::vector<std::string>>> phraseList;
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
            return 1;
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
        return 1;
    }
    if (vocab.size() > static_cast<size_t>(bank::kMaxWords)) {
        std::fprintf(stderr, "%zu words: the most a bank holds is %d\n", vocab.size(), bank::kMaxWords);
        return 1;
    }
    std::vector<std::string> missing, tooLong;
    for (const VocabWord& w : vocab) {
        if (w.name.size() > static_cast<size_t>(bank::kMaxNameLength)) tooLong.push_back(w.name);
        if (w.wav.empty()) missing.push_back(w.name);
    }
    if (!tooLong.empty()) {
        for (const std::string& n : tooLong) std::fprintf(stderr, "name too long (max %d): %s\n", bank::kMaxNameLength, n.c_str());
        return 1;
    }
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
    return writeUf2Beside(outPath, img);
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

int usage() {
    std::fprintf(stderr,
                 "usage: bank_tool make DIR OUT.cvbank [--name NAME] [--say VOICE]\n"
                 "       bank_tool pack OUT.cvbank IN.cvbank...\n"
                 "       bank_tool build OUT.cvbank\n"
                 "       bank_tool info FILE.cvbank\n"
                 "       bank_tool uf2 IN.cvbank OUT.uf2\n"
                 "       bank_tool render IN.cvbank OUTDIR\n");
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
