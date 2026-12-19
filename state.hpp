#pragma once

#include <Geode/Geode.hpp>
#include <cstdint>
#include <array>
#include <deque>

namespace ib {

    struct Stage {
        int all;
        int wave;
        const char* label;
        const char* desc;
    };

    inline constexpr int kStageCount = 6;

    inline constexpr Stage kStages[kStageCount] = {
        {2, 2, "PRO", "STAGE 0: PRO | Legacy 2 ticks All | 2 ticks Wave (v1.0 2/2 behavior)"},
        {2, 2, "2/2", "STAGE 1: 2 ticks All | 2 ticks Wave (0.5f @ 60fps)"},
        {4, 4, "4/4", "STAGE 2: 4 ticks All | 4 ticks Wave (1.0f @ 60fps)"},
        {8, 8, "8/8", "STAGE 3: 8 ticks All | 8 ticks Wave (2.0f @ 60fps)"},
        {16, 8, "16/8", "STAGE 4: 16 ticks All | 8 ticks Wave (4.0f / 2.0f @ 60fps)"},
        {0, 0, "OFF", "STAGE 5: OFF (100% raw input)"}
    };

    struct QueuedInput {
        int ticksRemaining = 0;
        bool isDown = false;
    };

    struct SimInfo {
        bool abort = false;
        bool timedOut = false;
        int ticks = 0;
    };

    struct State {
        PlayerObject* ghost1 = nullptr;
        PlayerObject* ghost2 = nullptr;
        cocos2d::CCNode* holder = nullptr;

        bool simulating = false;
        bool injecting = false;
        bool simDied = false;
        bool simHitPortal = false;
        bool lastDown = false;
        bool prevDown = false;
        bool lastIsP1 = true;
        bool enabled = true;

        int stage = 0;
        int limitAll = 2;
        int limitWave = 2;

        // Ordered input queue: unlike the old single pending/flagD pair, this
        // preserves every press/release edge during rapid touch sequences.
        std::deque<QueuedInput> queuedInputs;

        // Thinking Space profile: enhanced Wave features are gated by the exact
        // level-string fingerprint and the six Wave sections parsed from its file.
        bool targetLevel = false;
        int activeWaveSection = -1;
        bool lateCompensation = true;
        bool waveSpamStabilizer = true;
        bool timingPrediction = true;
        int lateWindowMs = 20;
        std::array<std::int64_t, 8> waveHoldSamplesUs{};
        std::array<std::int64_t, 8> waveGapSamplesUs{};
        int waveHoldCount = 0;
        int waveGapCount = 0;
        int waveHoldNext = 0;
        int waveGapNext = 0;
        std::int64_t lastWavePressUs = 0;
        std::int64_t lastWaveReleaseUs = 0;
        bool waveTimingHasEdge = false;
        bool waveTimingRawDown = false;

        float stepDt = 0.25f;
        float firstStepScale = 1.f;
        float tickStartX = 0.f;
        float tickDeltaX = 0.f;
        bool inRealUpdate = false;
        int sinceInput = 999;
        int rapidCount = 0;
        bool simBroken = false;

        double tickCostUs = 40.0;
        double setupCostUs = 100.0;
        unsigned dtCounter = 0;
        bool ghostsPaused = false;

        int budgetMs = 8;
        bool showButton = true;
        bool showBg = true;
        int opacity = 55;
        bool logSaves = false;

        int colorBg = 0x202040;
        int colorBorder = 0xFFFFFF;
        int colorText = 0xFFFFFF;
        int colorBtn = 0x3399FF;
    };

    inline State g_state;
    inline State& S() {
        return g_state;
    }

    // Etapas
    void applyStage(int stage);
    void setStage(int stage);
    void cycleStage();
    void loadSettings();

    // Botón flotante
    bool cfgShowButton();
    void cfgSetShowButton(bool v);

    // Fondo del botón
    bool cfgShowBg();
    void cfgSetShowBg(bool v);

    // Opacidad
    int cfgOpacity();
    void cfgSetOpacity(int v);

    // Colores
    int cfgColorBg();
    void cfgSetColorBg(int c);

    int cfgColorBorder();
    void cfgSetColorBorder(int c);

    int cfgColorText();
    void cfgSetColorText(int c);

    int cfgColorBtn();
    void cfgSetColorBtn(int c);

    // Ajustes de rendimiento
    bool cfgLogSaves();
    void cfgSetLogSaves(bool v);

    int cfgBudgetMs();
    void cfgSetBudgetMs(int v);

    // Ciclo de vida
    void createGhosts(PlayLayer* pl);
    void destroyGhosts();
    void resetRuntime();

    // Interfaz
    void onStageChanged();
    void onSaved(int ticks);
    void attachHud(cocos2d::CCNode* parent);
    void openMenu();

}
