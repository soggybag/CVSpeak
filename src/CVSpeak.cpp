// VCV Rack wrapper for the CVSpeak DSP core. Keep this thin: map params and
// ports onto cvspeak::VoiceInputs, detect edges and run the core. All sound
// and menu logic belongs in dsp/ so the RP2350 firmware behaves the same.

#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <osdialog.h>

#include "plugin.hpp"
#include "panel_layout.hpp"
#include "cvspeak/bank.h"
#include "cvspeak/framebuffer.h"
#include "cvspeak/sequencer.h"
#include "cvspeak/ui.h"
#include "cvspeak/voice.h"

struct CVSpeak : Module {
    // Append new ids at the end of each enum: saved patches store them by index.
    enum ParamId {
        PITCH_PARAM,
        SPEAK_PARAM,
        SELECT_PARAM,      // legacy (v2.0.x knob); the encoder selects now
        SPEED_PARAM,
        INTONATION_PARAM,
        CHIRP_PARAM,       // legacy; now a menu setting
        MODE_PARAM,        // legacy; now a menu setting
        FORMANT_PARAM,
        BEND_PARAM,
        BLEND_PARAM,
        BACK_PARAM,
        PARAMS_LEN
    };
    enum InputId {
        TRIG_INPUT,
        RESET_INPUT,
        VOCT_INPUT,
        SELECT_INPUT,
        SPEED_INPUT,
        FORMANT_INPUT,
        BEND_INPUT,
        CARRIER_INPUT,
        INPUTS_LEN
    };
    enum OutputId { AUDIO_OUTPUT, EOW_OUTPUT, OUTPUTS_LEN };
    enum LightId { SPEAKING_LIGHT, LIGHTS_LEN };

    cvspeak::Voice voice;
    cvspeak::Ui ui;
    cvspeak::SelectCv selectCv;
    dsp::SchmittTrigger trigIn, resetIn, speakButton, backButton;
    dsp::PulseGenerator eowPulse;

    // Encoder events from the GUI thread, applied in process() so the UI
    // state only changes on the audio thread (as on the hardware's UI core).
    std::atomic<int> encoderTurns{0};
    std::atomic<int> encoderPushes{0};

    // Written by the audio thread, read by the display.
    cvspeak::UiStatus status;

    // View option: draw the display at the real 1.3" OLED size.
    bool hardwareDisplay = false;

    // Word banks: a .cvbank file holds one bank or a library of several
    // (see dsp/include/cvspeak/bank.h); the built-in bank is always added last.
    // Every file loaded is kept until the module is deleted: the display may
    // still be drawing from the old one when the audio thread switches, and
    // banks are small (~150 bytes a word). Only the GUI thread touches `loaded`.
    struct LoadedLibrary {
        std::vector<uint8_t> image;
        cvspeak::BankLibrary library;
    };
    std::vector<std::unique_ptr<LoadedLibrary>> loaded;
    std::string bankPath;   // empty = built-in only
    std::string bankError;  // why the last load failed, for the menu
    // Set by the GUI thread, taken by process(). Null = nothing pending.
    std::atomic<const cvspeak::BankLibrary*> pendingLibrary{nullptr};
    static const cvspeak::BankLibrary& builtinOnly() {
        static const cvspeak::BankLibrary lib = [] {
            cvspeak::BankLibrary l;
            l.add(cvspeak::Bank::builtin());
            return l;
        }();
        return lib;
    }

    // Reads and checks a bank file. Returns null (and sets bankError) on failure.
    const cvspeak::BankLibrary* readLibrary(const std::string& path) {
        auto ll = std::make_unique<LoadedLibrary>();
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) {
            bankError = "can't open " + system::getFilename(path);
            return nullptr;
        }
        uint8_t buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) ll->image.insert(ll->image.end(), buf, buf + n);
        std::fclose(f);
        int skipped = 0;
        const cvspeak::BankStatus st = ll->library.addImage(ll->image.data(), ll->image.size(), &skipped);
        if (st != cvspeak::BankStatus::Ok) {
            bankError = system::getFilename(path) + ": " + cvspeak::bankStatusName(st);
            return nullptr;
        }
        bankError = skipped ? string::f("%d damaged bank(s) skipped", skipped) : "";
        ll->library.add(cvspeak::Bank::builtin());
        loaded.push_back(std::move(ll));
        return &loaded.back()->library;
    }

    // GUI thread. An empty path goes back to the built-in bank alone. On
    // failure the current banks stay.
    void useBankFile(const std::string& path) {
        const cvspeak::BankLibrary* lib = &builtinOnly();
        if (!path.empty() && !(lib = readLibrary(path))) return;
        bankPath = path;
        if (path.empty()) bankError.clear();
        pendingLibrary.store(lib);
    }

    CVSpeak() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        configParam(PITCH_PARAM, -2.f, 2.f, -1.f, "Pitch", " Hz", 2.f, dsp::FREQ_C4);
        configButton(SPEAK_PARAM, "Speak (manual trigger)");
        configParam(SPEED_PARAM, -2.f, 2.f, 0.f, "Speed", "x", 2.f);
        configParam(FORMANT_PARAM, -1.f, 1.f, 0.f, "Formant (vocal tract size)", "x", 2.f);
        configParam(BEND_PARAM, 0.f, 1.f, 0.f, "Bend (circuit-bent glitches; clean below 10%)", "%", 0.f, 100.f);
        configParam(BLEND_PARAM, 0.f, 1.f, 1.f, "Blend (internal buzz to Carrier In)", "%", 0.f, 100.f);
        configParam(INTONATION_PARAM, 0.f, 1.f, 1.f, "Intonation (0 = monotone, 100% = natural)", "%", 0.f, 100.f);
        configButton(BACK_PARAM, "Back (main screen: next mode - Word, Phrase, Scan, Turing)");

        // Legacy params: kept so old patches can be migrated (see fromJson).
        // They have no widgets and aren't randomized.
        configParam(SELECT_PARAM, 0.f, 1.f, 0.f, "Select (legacy)");
        configParam(CHIRP_PARAM, 0.f, 1.f, 0.5f, "Chirp (legacy)");
        configParam(MODE_PARAM, 0.f, 1.f, 0.f, "Mode (legacy)");
        for (int id : {SELECT_PARAM, CHIRP_PARAM, MODE_PARAM})
            getParamQuantity(id)->randomizeEnabled = false;

        configInput(TRIG_INPUT, "Trigger (speak / next word)");
        configInput(RESET_INPUT, "Reset (back to the phrase's first word)");
        configInput(VOCT_INPUT, "Pitch (1V/oct)");
        configInput(SELECT_INPUT, "Select CV (Word/Phrase: one item per semitone; Scan: word position; Turing: CHANGE, 5 V = full)");
        configInput(SPEED_INPUT, "Speed CV (+/-5 V sweeps the knob range)");
        configInput(FORMANT_INPUT, "Formant CV (+/-5 V sweeps the knob range)");
        configInput(BEND_INPUT, "Bend CV (0-10 V)");
        configInput(CARRIER_INPUT, "Carrier (audio to speak through)");
        configOutput(AUDIO_OUTPUT, "Audio");
        configOutput(EOW_OUTPUT, "End of word trigger");
        onSampleRateChange();
        voice.seed(random::u32());
    }

    void onSampleRateChange() override {
        voice.setSampleRate(APP->engine->getSampleRate());
    }

    void onReset(const ResetEvent& e) override {
        Module::onReset(e);
        const cvspeak::BankLibrary* lib = &ui.library();  // keep the loaded banks
        ui = cvspeak::Ui{};
        ui.setLibrary(lib);
    }

    void process(const ProcessArgs& args) override {
        if (const cvspeak::BankLibrary* lib = pendingLibrary.exchange(nullptr)) {
            ui.settings().bank = 0;
            ui.setLibrary(lib);
        }
        if (encoderTurns.load(std::memory_order_relaxed)) ui.turn(encoderTurns.exchange(0));
        if (encoderPushes.load(std::memory_order_relaxed))
            for (int n = encoderPushes.exchange(0); n > 0; --n) ui.push();
        if (backButton.process(params[BACK_PARAM].getValue())) ui.back();
        if (&ui.bank() != &voice.bank()) voice.setBank(&ui.bank());  // BANK menu or a new file

        const cvspeak::Settings& s = ui.settings();
        const bool selPatched = inputs[SELECT_INPUT].isConnected();
        const float selVolts = selPatched ? inputs[SELECT_INPUT].getVoltage() : 0.f;
        const int cvOffset = selPatched ? selectCv.process(selVolts) : 0;
        const cvspeak::Selection sel = cvspeak::resolveSelection(ui.bank(), s, cvOffset, selVolts);
        const int selected = sel.selected;

        cvspeak::VoiceInputs in;
        // Rack's convention: rising edge above ~1 V, re-armed below ~0.1 V.
        // The button ORs with the jack, so it can kick-start an EOW -> TRIG loop.
        const bool jackTrig = trigIn.process(inputs[TRIG_INPUT].getVoltage(), 0.1f, 1.f);
        const bool buttonTrig = speakButton.process(params[SPEAK_PARAM].getValue());
        in.trig = jackTrig || buttonTrig;
        in.reset = resetIn.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f);
        in.mode = s.mode;
        in.word = selected;
        in.phrase = selected;
        in.position = sel.position;
        in.change = sel.change;
        in.length = s.length;
        in.trigSkip = s.trigSkip;
        in.pitch = params[PITCH_PARAM].getValue() + inputs[VOCT_INPUT].getVoltage() + s.tune / 1200.f;
        // CV: +/-5 V sweeps a bipolar knob's whole range; Bend takes 0-10 V.
        in.speed = std::exp2(params[SPEED_PARAM].getValue() + 0.4f * inputs[SPEED_INPUT].getVoltage());
        in.intonation = params[INTONATION_PARAM].getValue();
        in.chirp = s.chirp;
        in.formant = params[FORMANT_PARAM].getValue() + 0.2f * inputs[FORMANT_INPUT].getVoltage();
        in.bend = params[BEND_PARAM].getValue() + 0.1f * inputs[BEND_INPUT].getVoltage();
        float carrier = inputs[CARRIER_INPUT].getVoltage() / 5.f;
        in.carrier = inputs[CARRIER_INPUT].isConnected() ? &carrier : nullptr;
        in.blend = params[BLEND_PARAM].getValue();

        float sample;
        cvspeak::VoiceOutputs outs;
        voice.process(in, &sample, 1, outs);
        if (outs.eow) eowPulse.trigger(1e-3f);

        outputs[AUDIO_OUTPUT].setVoltage(5.f * sample);
        outputs[EOW_OUTPUT].setVoltage(eowPulse.process(args.sampleTime) ? 10.f : 0.f);
        lights[SPEAKING_LIGHT].setBrightness(voice.speaking() ? 1.f : 0.f);

        status.selected = selected;
        status.cvOffset = sel.cvOffset;
        status.sel = sel;
        status.turingBits = voice.sequencer().turingRegister().bits();
        status.turingLength = voice.sequencer().turingRegister().length();
        status.turingStep = voice.sequencer().turingRegister().stepInLoop();
        status.speaking = voice.speaking();
        status.speakingWord = voice.currentWord();
        status.seqPhrase = voice.sequencer().phrase();
        status.spokenPos = voice.sequencer().spokenPosition();
        status.nextPos = voice.sequencer().nextPosition();
    }

    // Settings are saved by name where possible, so patches survive
    // vocabulary edits that shift the word and phrase indices.
    json_t* dataToJson() override {
        const cvspeak::Settings& s = ui.settings();
        json_t* rootJ = json_object();
        static const char* const kModeKeys[] = {"word", "phrase", "scan", "turing"};
        json_object_set_new(rootJ, "mode", json_string(kModeKeys[static_cast<int>(s.mode)]));
        json_object_set_new(rootJ, "change", json_real(s.change));
        json_object_set_new(rootJ, "length", json_integer(s.length));
        const cvspeak::Bank& bank = ui.bank();
        if (bank.numWords() > 0) json_object_set_new(rootJ, "word", json_string(bank.wordName(s.word)));
        if (bank.numPhrases() > 0) json_object_set_new(rootJ, "phrase", json_string(bank.phrase(s.phrase).text));
        if (!bankPath.empty()) json_object_set_new(rootJ, "bank", json_string(bankPath.c_str()));
        json_object_set_new(rootJ, "bankName", json_string(bank.name()));
        json_object_set_new(rootJ, "bankIndex", json_integer(s.bank));
        json_object_set_new(rootJ, "wordIndex", json_integer(s.word));
        json_object_set_new(rootJ, "phraseIndex", json_integer(s.phrase));
        json_object_set_new(rootJ, "chirp", json_real(s.chirp));
        json_object_set_new(rootJ, "tune", json_integer(s.tune));
        json_object_set_new(rootJ, "trig", json_string(s.trigSkip ? "skip" : "cut"));
        json_object_set_new(rootJ, "hardwareDisplay", json_boolean(hardwareDisplay));
        return rootJ;
    }

    void dataFromJson(json_t* rootJ) override {
        // The bank first, so the word and phrase names below resolve in it.
        // If the file has gone, the built-in bank plays and the path is kept
        // (saved again) so moving the file back restores it.
        const char* path = json_string_value(json_object_get(rootJ, "bank"));
        const cvspeak::BankLibrary* lib = &builtinOnly();
        bankPath = path ? path : "";
        bankError.clear();
        if (path) {
            if (const cvspeak::BankLibrary* l = readLibrary(path)) lib = l;
        }
        cvspeak::Settings& s = ui.settings();
        // The bank by name (survives reordering the library), else by index.
        s.bank = 0;
        if (json_t* j = json_object_get(rootJ, "bankIndex")) s.bank = json_integer_value(j);
        const int named = lib->find(json_string_value(json_object_get(rootJ, "bankName")));
        if (named >= 0) s.bank = named;
        ui.setLibrary(lib);
        pendingLibrary.store(lib);
        const cvspeak::Bank* bank = &ui.bank();

        if (const char* m = json_string_value(json_object_get(rootJ, "mode"))) {
            static const char* const kModeKeys[] = {"word", "phrase", "scan", "turing"};
            s.mode = cvspeak::Mode::Word;
            for (int i = 0; i < cvspeak::kNumModes; ++i)
                if (std::strcmp(m, kModeKeys[i]) == 0) s.mode = static_cast<cvspeak::Mode>(i);
        }
        if (json_t* j = json_object_get(rootJ, "change")) s.change = json_number_value(j);
        if (json_t* j = json_object_get(rootJ, "length")) s.length = json_integer_value(j);
        if (json_t* j = json_object_get(rootJ, "wordIndex")) s.word = json_integer_value(j);
        if (json_t* j = json_object_get(rootJ, "phraseIndex")) s.phrase = json_integer_value(j);
        if (const char* name = json_string_value(json_object_get(rootJ, "word"))) {
            const int i = bank->findWord(name);
            if (i >= 0) s.word = i;
        }
        if (const char* text = json_string_value(json_object_get(rootJ, "phrase"))) {
            const int i = bank->findPhrase(text);
            if (i >= 0) s.phrase = i;
        }
        if (json_t* j = json_object_get(rootJ, "chirp")) s.chirp = json_number_value(j);
        json_t* tune = json_object_get(rootJ, "tune");
        s.tune = tune ? json_integer_value(tune) : 0;
        const char* trig = json_string_value(json_object_get(rootJ, "trig"));
        s.trigSkip = trig && std::strcmp(trig, "skip") == 0;
        if (json_t* j = json_object_get(rootJ, "hardwareDisplay")) hardwareDisplay = json_boolean_value(j);
        ui.clampSettings();
    }

    // Patches from v2.0.x have no "data": take the settings from the old
    // Select knob, Mode switch and Chirp knob. (Intonation is a knob again,
    // on its original param id, so it loads by itself.)
    void fromJson(json_t* rootJ) override {
        Module::fromJson(rootJ);
        if (json_object_get(rootJ, "data")) return;
        cvspeak::Settings& s = ui.settings();
        const float knob = params[SELECT_PARAM].getValue();
        s.mode = params[MODE_PARAM].getValue() > 0.5f ? cvspeak::Mode::Phrase : cvspeak::Mode::Word;
        s.word = cvspeak::selectIndex(knob, 0.f, ui.bank().numWords());
        s.phrase = cvspeak::selectIndex(knob, 0.f, ui.bank().numPhrases());
        s.chirp = params[CHIRP_PARAM].getValue();
        ui.clampSettings();
    }
};

static Vec mm(panel::Mm p) { return mm2px(Vec(p.x, p.y)); }

// Draws the shared UI's framebuffer. The pixels are the same ones the
// hardware sends to its OLED.
struct OledDisplay : Widget {
    CVSpeak* module = nullptr;
    cvspeak::Framebuffer fb;

    const NVGcolor lit = nvgRGB(0x9f, 0xe7, 0xff);
    const NVGcolor glass = nvgRGB(0x05, 0x08, 0x0a);

    void step() override {
        const bool hw = module && module->hardwareDisplay;
        const Vec oled = mm(panel::kOledSize);
        box.size = hw ? oled : oled.mult(panel::kVcvDisplayScale);
        box.pos = mm(panel::kDisplay).minus(box.size.div(2.f));
        Widget::step();
    }

    void draw(const DrawArgs& args) override {
        // Glass around the active area.
        const float m = mm2px(1.5f);
        nvgBeginPath(args.vg);
        nvgRoundedRect(args.vg, -m, -m, box.size.x + 2 * m, box.size.y + 2 * m, mm2px(0.8f));
        nvgFillColor(args.vg, glass);
        nvgFill(args.vg);
    }

    void drawLayer(const DrawArgs& args, int layer) override {
        if (layer != 1) return Widget::drawLayer(args, layer);
        static const cvspeak::Ui previewUi;  // module browser
        if (module) {
            module->ui.render(fb, module->status);
        } else {
            previewUi.render(fb, cvspeak::UiStatus{});
        }

        // One rect per horizontal run of lit pixels.
        const float px = box.size.x / cvspeak::Framebuffer::kWidth;
        const float py = box.size.y / cvspeak::Framebuffer::kHeight;
        nvgSave(args.vg);
        nvgShapeAntiAlias(args.vg, false);  // no seams between rows
        nvgBeginPath(args.vg);
        for (int y = 0; y < cvspeak::Framebuffer::kHeight; ++y) {
            int x = 0;
            while (x < cvspeak::Framebuffer::kWidth) {
                if (!fb.pixel(x, y)) {
                    ++x;
                    continue;
                }
                const int start = x;
                while (x < cvspeak::Framebuffer::kWidth && fb.pixel(x, y)) ++x;
                nvgRect(args.vg, start * px, y * py, (x - start) * px, py);
            }
        }
        nvgFillColor(args.vg, lit);
        nvgFill(args.vg);
        nvgRestore(args.vg);
        Widget::drawLayer(args, layer);
    }
};

// Endless push encoder. Drag up/down or scroll to turn; click to push.
struct EncoderKnob : widget::OpaqueWidget {
    CVSpeak* module = nullptr;
    std::shared_ptr<window::Svg> bg, fg;
    float angle = 0.f;
    float dragPx = 0.f, scrollPx = 0.f;
    bool moved = false;

    static constexpr float kDragPxPerDetent = 12.f;
    static constexpr float kScrollPerDetent = 50.f;
    static constexpr int kDetentsPerTurn = 20;

    EncoderKnob() {
        bg = window::Svg::load(asset::system("res/ComponentLibrary/RoundLargeBlackKnob_bg.svg"));
        fg = window::Svg::load(asset::system("res/ComponentLibrary/RoundLargeBlackKnob.svg"));
        box.size = fg ? fg->getSize() : mm2px(Vec(12.f, 12.f));
    }

    void turn(int detents) {
        if (!detents) return;
        angle += detents * 2.f * M_PI / kDetentsPerTurn;
        moved = true;
        if (module) module->encoderTurns += detents;
    }

    void draw(const DrawArgs& args) override {
        if (bg) window::svgDraw(args.vg, bg->handle);
        if (!fg) return;
        nvgSave(args.vg);
        nvgTranslate(args.vg, box.size.x / 2, box.size.y / 2);
        nvgRotate(args.vg, angle);
        nvgTranslate(args.vg, -box.size.x / 2, -box.size.y / 2);
        window::svgDraw(args.vg, fg->handle);
        nvgRestore(args.vg);
    }

    // Leave right-clicks to the module's context menu.
    void onButton(const ButtonEvent& e) override {
        if (e.button == GLFW_MOUSE_BUTTON_LEFT) OpaqueWidget::onButton(e);
    }

    void onDragStart(const DragStartEvent& e) override {
        if (e.button != GLFW_MOUSE_BUTTON_LEFT) return;
        dragPx = 0.f;
        moved = false;
        if (settings::allowCursorLock) APP->window->cursorLock();
    }

    void onDragMove(const DragMoveEvent& e) override {
        if (e.button != GLFW_MOUSE_BUTTON_LEFT) return;
        dragPx += -e.mouseDelta.y;
        const int detents = static_cast<int>(dragPx / kDragPxPerDetent);
        dragPx -= detents * kDragPxPerDetent;
        turn(detents);
    }

    void onDragEnd(const DragEndEvent& e) override {
        if (e.button != GLFW_MOUSE_BUTTON_LEFT) return;
        if (settings::allowCursorLock) APP->window->cursorUnlock();
        if (!moved && module) module->encoderPushes += 1;
    }

    void onHoverScroll(const HoverScrollEvent& e) override {
        scrollPx += e.scrollDelta.y;
        const int detents = static_cast<int>(scrollPx / kScrollPerDetent);
        scrollPx -= detents * kScrollPerDetent;
        turn(detents);
        e.consume(this);
    }
};

// Positions come from src/panel_layout.hpp, generated with the artwork by
// tools/make_panel.py.
struct CVSpeakWidget : ModuleWidget {
    explicit CVSpeakWidget(CVSpeak* module) {
        setModule(module);
        setPanel(createPanel(asset::plugin(pluginInstance, "res/CVSpeak.svg")));

        addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
        addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
        addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
        addChild(createWidget<ScrewSilver>(
            Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

        auto* display = createWidget<OledDisplay>(Vec());
        display->module = module;
        display->step();  // size and place it before the first frame
        addChild(display);
        addChild(createLightCentered<SmallLight<GreenLight>>(mm(panel::kSpeakingLight), module,
                                                             CVSpeak::SPEAKING_LIGHT));

        // Encoder and Back beside the display, as on the hardware.
        auto* encoder = createWidgetCentered<EncoderKnob>(mm(panel::kEncoder));
        encoder->module = module;
        addChild(encoder);
        addParam(createParamCentered<VCVButton>(mm(panel::kBackButton), module, CVSpeak::BACK_PARAM));
        addParam(createParamCentered<VCVButton>(mm(panel::kSpeakButton), module, CVSpeak::SPEAK_PARAM));

        addParam(createParamCentered<RoundBlackKnob>(mm(panel::kPitchKnob), module, CVSpeak::PITCH_PARAM));
        addParam(createParamCentered<RoundBlackKnob>(mm(panel::kSpeedKnob), module, CVSpeak::SPEED_PARAM));
        addParam(createParamCentered<RoundBlackKnob>(mm(panel::kFormantKnob), module, CVSpeak::FORMANT_PARAM));
        addParam(createParamCentered<RoundBlackKnob>(mm(panel::kBendKnob), module, CVSpeak::BEND_PARAM));
        addParam(createParamCentered<RoundBlackKnob>(mm(panel::kBlendKnob), module, CVSpeak::BLEND_PARAM));
        addParam(
            createParamCentered<RoundBlackKnob>(mm(panel::kIntonationKnob), module, CVSpeak::INTONATION_PARAM));

        addInput(createInputCentered<PJ301MPort>(mm(panel::kTrigIn), module, CVSpeak::TRIG_INPUT));
        addInput(createInputCentered<PJ301MPort>(mm(panel::kResetIn), module, CVSpeak::RESET_INPUT));
        addInput(createInputCentered<PJ301MPort>(mm(panel::kVoctIn), module, CVSpeak::VOCT_INPUT));
        addInput(createInputCentered<PJ301MPort>(mm(panel::kSelectIn), module, CVSpeak::SELECT_INPUT));
        addInput(createInputCentered<PJ301MPort>(mm(panel::kSpeedIn), module, CVSpeak::SPEED_INPUT));
        addInput(createInputCentered<PJ301MPort>(mm(panel::kFormantIn), module, CVSpeak::FORMANT_INPUT));
        addInput(createInputCentered<PJ301MPort>(mm(panel::kBendIn), module, CVSpeak::BEND_INPUT));
        addInput(createInputCentered<PJ301MPort>(mm(panel::kCarrierIn), module, CVSpeak::CARRIER_INPUT));

        addOutput(createOutputCentered<PJ301MPort>(mm(panel::kEowOut), module, CVSpeak::EOW_OUTPUT));
        addOutput(createOutputCentered<PJ301MPort>(mm(panel::kAudioOut), module, CVSpeak::AUDIO_OUTPUT));
    }

    void appendContextMenu(Menu* menu) override {
        auto* module = getModule<CVSpeak>();
        if (!module) return;
        menu->addChild(new MenuSeparator);
        menu->addChild(createBoolPtrMenuItem("Hardware-size display (1.3\" OLED)", "", &module->hardwareDisplay));

        menu->addChild(new MenuSeparator);
        menu->addChild(createMenuLabel(module->bankPath.empty()
                                           ? "Word banks: built-in"
                                           : "Word banks: " + system::getFilename(module->bankPath)));
        menu->addChild(createMenuLabel(string::f("Bank %d of %d: %s (choose in the display's BANK menu)",
                                                 module->ui.settings().bank + 1, module->ui.library().count(),
                                                 module->ui.bank().name())));
        if (!module->bankError.empty()) menu->addChild(createMenuLabel("Not loaded: " + module->bankError));
        menu->addChild(createMenuItem("Load word banks...", "", [=]() {
            const std::string dir = module->bankPath.empty() ? "" : system::getDirectory(module->bankPath);
            osdialog_filters* filters = osdialog_filters_parse("CVSpeak word bank:cvbank");
            char* path = osdialog_file(OSDIALOG_OPEN, dir.empty() ? nullptr : dir.c_str(), nullptr, filters);
            osdialog_filters_free(filters);
            if (!path) return;
            module->useBankFile(path);
            std::free(path);
        }));
        if (!module->bankPath.empty())
            menu->addChild(createMenuItem("Use built-in words only", "", [=]() { module->useBankFile(""); }));
    }
};

Model* modelCVSpeak = createModel<CVSpeak, CVSpeakWidget>("CVSpeak");
