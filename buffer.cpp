// Predictive Input Buffer  (puerto Windows + Android)   v1.5.2
//
// Logica reconstruida a partir del binario original (v4.7 "Zero-Lag + Up Arrow Fix"):
//   * Al pulsar/soltar se simula la trayectoria con un jugador "fantasma".
//   * Si el input inmediato es peligroso, se prueban retrasos predictivos.
//     PRO adopta los limites 40/20 de Afterflow (todos los modos / wave).
//   * Etapas: PRO 40/20 -> 2/2 -> 4/4 -> 8/8 -> 16/8 -> OFF.
//   * En PC se cambia con F6; en Android con el boton flotante tactil (ui.cpp).
//
// Optimizaciones v1.2.0 (pensadas para gama media, p. ej. Helio G85 + 4 GB):
//   * Presupuesto de CPU por clic: si la prediccion no cabe, se deja pasar el input crudo.
//     Ajustable en el menu (por defecto 8 ms); PRO no bloquea el hilo de render para forzar busquedas largas.
//   * Horizonte adaptativo: mide el coste real del bucle de fisica en ESTE dispositivo,
//     incluso en simulaciones cortas, para que PRO no se quede bloqueado en horizontes de 1 tick.
//   * Copia completa del estado PlayerObject 2.2091 y updateRotation en cada tick fantasma.
//   * Sincronizacion sub-frame del primer tick inspirada en Afterflow.
//   * PRO explora cada tick como Afterflow; las etapas legacy conservan el muestreo reducido.
//   * Los nodos de los fantasmas (particulas, animaciones) se ponen en pausa: cero trabajo en reposo.
//   * Ajustes en cache y estado global (sin consultas ni guardas de inicializacion por tick).

#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/HardStreak.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/EffectGameObject.hpp>
#include <Geode/modify/RingObject.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>
#include <unordered_set>

#include "state.hpp"

// reloj en microsegundos (los tests lo sustituyen por uno falso)
#ifndef IB_NOW_US
#define IB_NOW_US() static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::microseconds>( \
    std::chrono::steady_clock::now().time_since_epoch()).count())
#endif

#ifdef GEODE_IS_WINDOWS
extern "C" __declspec(dllimport) short __stdcall GetAsyncKeyState(int vKey);
#endif

using namespace geode::prelude;

// ---------------------------------------------------------------------------
//  Ajustes / etapas
// ---------------------------------------------------------------------------
namespace ib {

    void applyStage(int s) {
        auto& st = S();
        st.stage = ((s % kStageCount) + kStageCount) % kStageCount;
        auto const& cfg = kStages[st.stage];
        st.enabled = cfg.all > 0;
        st.limitAll = cfg.all;
        st.limitWave = cfg.wave;
        st.queuedInputs.clear();
    }

    void setStage(int s) {
        applyStage(s);
        Mod::get()->setSavedValue<int>("stage", S().stage);
        log::info("[InputBuffer] {}", kStages[S().stage].desc);
        onStageChanged();
    }

    void cycleStage() {
        setStage(S().stage + 1);
    }

    void loadSettings() {
        auto* mod = Mod::get();
        auto& st = S();
        st.budgetMs = std::clamp(mod->getSavedValue<int>("budget-ms", 8), 1, 30);
        st.showButton = mod->getSavedValue<bool>("show-button", true);

        // Opacidad: permite valores desde 0% hasta 100%.
        st.opacity = std::clamp(mod->getSavedValue<int>("button-opacity", 55), 0, 100);

        st.logSaves = mod->getSavedValue<bool>("log-saves", false);
        st.lateCompensation = mod->getSavedValue<bool>("late-compensation", true);
        st.waveSpamStabilizer = mod->getSavedValue<bool>("wave-spam-stabilizer", true);
        st.timingPrediction = mod->getSavedValue<bool>("timing-prediction", true);
        st.lateWindowMs = std::clamp(mod->getSavedValue<int>("late-window-ms", 20), 0, 40);

        // Ajustes visuales usados por la interfaz tactil (ui.cpp).
        st.showBg = mod->getSavedValue<bool>("show-bg", true);
        st.colorBg = mod->getSavedValue<int>("color-bg", 0x202040);
        st.colorBorder = mod->getSavedValue<int>("color-border", 0xFFFFFF);
        st.colorText = mod->getSavedValue<int>("color-text", 0xFFFFFF);
        st.colorBtn = mod->getSavedValue<int>("color-btn", 0x3399FF);

        applyStage(mod->getSavedValue<int>("stage", 0));
        log::info("[InputBuffer] v4.7 LOADED (touch port, perf build) - {} | budget {} ms",
                  kStages[st.stage].desc, st.budgetMs);
    }

    // Los ajustes se leen una vez (cache) y se escriben al guardado solo al cambiarlos.
    bool cfgShowButton() { return S().showButton; }
    void cfgSetShowButton(bool v) { S().showButton = v; Mod::get()->setSavedValue<bool>("show-button", v); }

    // Fondo del HUD flotante.
    bool cfgShowBg() { return S().showBg; }
    void cfgSetShowBg(bool v) {
        S().showBg = v;
        Mod::get()->setSavedValue<bool>("show-bg", v);
    }

    // Colores personalizados del menu y del HUD.
    int cfgColorBg() { return S().colorBg; }
    void cfgSetColorBg(int c) {
        S().colorBg = c & 0xFFFFFF;
        Mod::get()->setSavedValue<int>("color-bg", S().colorBg);
    }

    int cfgColorBorder() { return S().colorBorder; }
    void cfgSetColorBorder(int c) {
        S().colorBorder = c & 0xFFFFFF;
        Mod::get()->setSavedValue<int>("color-border", S().colorBorder);
    }

    int cfgColorText() { return S().colorText; }
    void cfgSetColorText(int c) {
        S().colorText = c & 0xFFFFFF;
        Mod::get()->setSavedValue<int>("color-text", S().colorText);
    }

    int cfgColorBtn() { return S().colorBtn; }
    void cfgSetColorBtn(int c) {
        S().colorBtn = c & 0xFFFFFF;
        Mod::get()->setSavedValue<int>("color-btn", S().colorBtn);
    }

    int cfgOpacity() { return S().opacity; }
    void cfgSetOpacity(int v) {
        S().opacity = std::clamp(v, 0, 100);
        Mod::get()->setSavedValue<int>("button-opacity", S().opacity);
    }

    bool cfgLogSaves() { return S().logSaves; }
    void cfgSetLogSaves(bool v) { S().logSaves = v; Mod::get()->setSavedValue<bool>("log-saves", v); }

    int cfgBudgetMs() { return S().budgetMs; }
    void cfgSetBudgetMs(int v) {
        S().budgetMs = std::clamp(v, 1, 30);
        Mod::get()->setSavedValue<int>("budget-ms", S().budgetMs);
    }

    void resetRuntime() {
        auto& st = S();
        st.simulating = false;
        st.injecting = false;
        st.simDied = false;
        st.simHitPortal = false;
        st.lastDown = false;
        st.prevDown = false;
        st.lastIsP1 = true;
        st.queuedInputs.clear();
        st.activeWaveSection = -1;
        st.lastWavePressUs = 0;
        st.lastWaveReleaseUs = 0;
        st.waveTimingHasEdge = false;
        st.waveTimingRawDown = false;
        st.sinceInput = 999;
        st.rapidCount = 0;
        st.firstStepScale = 1.f;
        st.tickStartX = 0.f;
        st.tickDeltaX = 0.f;
        st.inRealUpdate = false;
        st.stepDt = 0.25f;
        st.tickCostUs = 40.0;
        st.setupCostUs = 100.0;
    }

}

$on_mod(Loaded) {
    ib::loadSettings();
}

// ---------------------------------------------------------------------------
//  Utilidades (toleran diferencias entre versiones de los bindings)
// ---------------------------------------------------------------------------
namespace ibx {
namespace {

    constexpr std::uint64_t typeBit(GameObjectType type) {
        return 1ull << static_cast<unsigned>(type);
    }

    // Keep the same collision/interactable families as Afterflow. The old numeric
    // mask only retained solids, hazards and slopes, so it silently skipped pads,
    // rings and gravity portals during prediction.
    constexpr std::uint64_t kCollMask =
        typeBit(GameObjectType::Solid) | typeBit(GameObjectType::Hazard) |
        typeBit(GameObjectType::Slope) | typeBit(GameObjectType::CollisionObject) |
        typeBit(GameObjectType::AnimatedHazard);

    constexpr std::uint64_t kInteractMask =
        typeBit(GameObjectType::YellowJumpPad) | typeBit(GameObjectType::PinkJumpPad) |
        typeBit(GameObjectType::RedJumpPad) | typeBit(GameObjectType::GravityPad) |
        typeBit(GameObjectType::SpiderPad) | typeBit(GameObjectType::YellowJumpRing) |
        typeBit(GameObjectType::PinkJumpRing) | typeBit(GameObjectType::RedJumpRing) |
        typeBit(GameObjectType::GravityRing) | typeBit(GameObjectType::GreenRing) |
        typeBit(GameObjectType::DropRing) | typeBit(GameObjectType::CustomRing) |
        typeBit(GameObjectType::DashRing) | typeBit(GameObjectType::GravityDashRing) |
        typeBit(GameObjectType::SpiderOrb) | typeBit(GameObjectType::InverseGravityPortal) |
        typeBit(GameObjectType::NormalGravityPortal) | typeBit(GameObjectType::GravityTogglePortal);

    // Port the portal handling used by Afterflow: mode portals terminate a
    // prediction candidate, size portals update the ghost scale, and speed
    // portals update only the ghost's movement speed. They must not execute
    // EffectGameObject::triggerObject against the live level during prediction.
    constexpr std::uint64_t kModePortalMask =
        typeBit(GameObjectType::ShipPortal) | typeBit(GameObjectType::CubePortal) |
        typeBit(GameObjectType::BallPortal) | typeBit(GameObjectType::UfoPortal) |
        typeBit(GameObjectType::WavePortal) | typeBit(GameObjectType::RobotPortal) |
        typeBit(GameObjectType::SpiderPortal) | typeBit(GameObjectType::SwingPortal) |
        typeBit(GameObjectType::DualPortal) | typeBit(GameObjectType::SoloPortal) |
        typeBit(GameObjectType::TeleportPortal) | typeBit(GameObjectType::TeleportOrb);

    constexpr std::uint64_t kSizePortalMask =
        typeBit(GameObjectType::RegularSizePortal) | typeBit(GameObjectType::MiniSizePortal);

    constexpr std::uint64_t kPlainPadSnapshotMask =
        typeBit(GameObjectType::YellowJumpPad) | typeBit(GameObjectType::PinkJumpPad) |
        typeBit(GameObjectType::RedJumpPad) | typeBit(GameObjectType::GravityPad) |
        typeBit(GameObjectType::SpiderPad);

#define IB_FLAG(fn, member)                                  \
    template <class T>                                       \
    bool fn(T* p) {                                          \
        if constexpr (requires { p->member; }) {             \
            return static_cast<bool>(p->member);             \
        } else {                                             \
            return false;                                    \
        }                                                    \
    }

    IB_FLAG(flagShip, m_isShip)
    IB_FLAG(flagBird, m_isBird)      // UFO
    IB_FLAG(flagDart, m_isDart)      // wave
    IB_FLAG(flagRobot, m_isRobot)
    IB_FLAG(flagSwing, m_isSwing)
    IB_FLAG(flagDead, m_isDead)
    IB_FLAG(flagGround, m_isOnGround)
#undef IB_FLAG

    template <class T>
    float vehicleSize(T* p) {
        if constexpr (requires { p->m_vehicleSize; }) {
            return static_cast<float>(p->m_vehicleSize);
        } else {
            return 1.f;
        }
    }

    template <class L>
    bool dualOn(L* l) {
        if constexpr (requires { l->m_gameState.m_isDualMode; }) {
            return static_cast<bool>(l->m_gameState.m_isDualMode);
        } else {
            return l->m_player2 != nullptr;
        }
    }

    template <class L>
    bool platformerLevel(L* l) {
        if constexpr (requires { l->m_levelSettings->m_platformerMode; }) {
            return l->m_levelSettings && l->m_levelSettings->m_platformerMode;
        } else {
            return false;
        }
    }

    // Fingerprint of the exact k4 level string in the supplied Thinking Space copy.
    // Name alone is not enough: duplicated/custom levels can share a title.
    template <class L>
    bool isThinkingSpaceCopy(L* level) {
        if (!level) return false;
        if constexpr (requires { level->m_levelName.c_str(); level->m_levelString.c_str(); level->m_levelString.size(); }) {
            std::string_view name(level->m_levelName.c_str());
            auto const& data = level->m_levelString;
            if (name != "Thinking Space 2") return false;
            // GD 2.2091 may expose the stored URL-base64 k4 text or the
            // decompressed level string, depending on the load path.
            const bool encoded = data.size() == 191396;
            const bool decoded = data.size() == 1064863;
            if (!encoded && !decoded) return false;
            std::uint64_t hash = 14695981039346656037ull;
            auto const* bytes = reinterpret_cast<unsigned char const*>(data.c_str());
            for (std::size_t i = 0; i < data.size(); ++i) {
                hash ^= bytes[i];
                hash *= 1099511628211ull;
            }
            return (encoded && hash == 0x61ab3cbcfc20469cull) ||
                   (decoded && hash == 0x9c7f5236154cfca7ull);
        }
        return false;
    }

    // Wave portal x-coordinates and the next mode transition were extracted from
    // the supplied level string (IDs: 47 = Wave; 13/99/101/10/11/12 = mode exits).
    // A small margin tolerates the player's collision box crossing a portal.
    struct WaveSection { float begin; float end; };
    constexpr WaveSection kThinkingSpaceWaveSections[] = {
        {14355.f, 14550.f},
        {15030.f, 15330.f},
        {17522.f, 18120.f},
        {23536.f, 23934.f},
        {26616.f, 26710.f},
        {26760.f, 26932.f},
    };

    int thinkingSpaceWaveSection(float x) {
        for (int i = 0; i < 6; ++i) {
            auto const& section = kThinkingSpaceWaveSections[i];
            if (x >= section.begin && x <= section.end) return i;
        }
        return -1;
    }

    void clearWaveTimingSamples(ib::State& st) {
        st.waveHoldSamplesUs.fill(0);
        st.waveGapSamplesUs.fill(0);
        st.waveHoldCount = st.waveGapCount = 0;
        st.waveHoldNext = st.waveGapNext = 0;
        st.lastWavePressUs = st.lastWaveReleaseUs = 0;
        st.waveTimingHasEdge = false;
        st.waveTimingRawDown = false;
    }

    std::int64_t sampleMedian(std::array<std::int64_t, 8> const& samples, int count) {
        if (count <= 0) return 0;
        std::array<std::int64_t, 8> sorted = samples;
        std::sort(sorted.begin(), sorted.begin() + count);
        return sorted[static_cast<std::size_t>((count - 1) / 2)];
    }

    void addTimingSample(std::array<std::int64_t, 8>& samples, int& count, int& next, std::int64_t value) {
        if (value <= 0) return;
        samples[static_cast<std::size_t>(next)] = value;
        next = (next + 1) % static_cast<int>(samples.size());
        count = std::min(count + 1, static_cast<int>(samples.size()));
    }

    // Returns how many 240-Hz physics ticks late the current edge is relative to
    // the learned cadence. This cannot rewind physics; it only reduces future delay.
    int recordWaveTiming(bool down, int section) {
        auto& st = ib::S();
        if (section < 0) return 0;
        if (st.activeWaveSection != section) {
            clearWaveTimingSamples(st);
            st.activeWaveSection = section;
        }
        const std::int64_t now = IB_NOW_US();
        if (st.waveTimingHasEdge && st.waveTimingRawDown == down) return 0;

        int lateTicks = 0;
        constexpr double kTickUs = 1000000.0 / 240.0;
        if (down) {
            const auto expectedGap = sampleMedian(st.waveGapSamplesUs, st.waveGapCount);
            if (st.lastWaveReleaseUs > 0 && st.waveGapCount >= 2 && expectedGap > 0) {
                const auto lateUs = now - (st.lastWaveReleaseUs + expectedGap);
                if (lateUs > 0 && lateUs <= static_cast<std::int64_t>(st.lateWindowMs) * 1000) {
                    lateTicks = static_cast<int>(std::llround(lateUs / kTickUs));
                }
            }
            if (st.lastWaveReleaseUs > 0 && now > st.lastWaveReleaseUs) {
                addTimingSample(st.waveGapSamplesUs, st.waveGapCount, st.waveGapNext, now - st.lastWaveReleaseUs);
            }
            st.lastWavePressUs = now;
        } else {
            const auto expectedHold = sampleMedian(st.waveHoldSamplesUs, st.waveHoldCount);
            if (st.lastWavePressUs > 0 && st.waveHoldCount >= 2 && expectedHold > 0) {
                const auto lateUs = now - (st.lastWavePressUs + expectedHold);
                if (lateUs > 0 && lateUs <= static_cast<std::int64_t>(st.lateWindowMs) * 1000) {
                    lateTicks = static_cast<int>(std::llround(lateUs / kTickUs));
                }
            }
            if (st.lastWavePressUs > 0 && now > st.lastWavePressUs) {
                addTimingSample(st.waveHoldSamplesUs, st.waveHoldCount, st.waveHoldNext, now - st.lastWavePressUs);
            }
            st.lastWaveReleaseUs = now;
        }
        st.waveTimingHasEdge = true;
        st.waveTimingRawDown = down;
        return std::clamp(lateTicks, 0, 10);
    }

    int predictedOppositeTicks(bool down) {
        auto const& st = ib::S();
        constexpr double kTickUs = 1000000.0 / 240.0;
        const auto duration = down
            ? sampleMedian(st.waveHoldSamplesUs, st.waveHoldCount)
            : sampleMedian(st.waveGapSamplesUs, st.waveGapCount);
        if (duration <= 0) return -1;
        return std::clamp(static_cast<int>(std::llround(duration / kTickUs)), 1, 80);
    }

    template <class L>
    float timeWarp(L* l) {
        if constexpr (requires { l->m_gameState.m_timeWarp; }) {
            return static_cast<float>(l->m_gameState.m_timeWarp);
        } else {
            return 1.f;
        }
    }

    // Retrasos que se prueban: 1,2,3,4 y luego de 2 en 2 (6,8,10,...).
    // A partir de 4 ticks (1 frame @240) la diferencia de 1 tick no se nota y se ahorran simulaciones.
    constexpr int nextDelay(int d) {
        return d < 4 ? d + 1 : d + 2;
    }

    // Pone en pausa el scheduler y las acciones de todo el arbol: las particulas y animaciones
    // del fantasma no hacen trabajo en reposo (el fisica se avanza a mano con update()).
    void pauseTree(CCNode* n) {
        if (!n) return;
        n->pauseSchedulerAndActions();
        auto* kids = n->getChildren();
        if (!kids) return;
        for (unsigned i = 0, c = kids->count(); i < c; ++i) {
            pauseTree(static_cast<CCNode*>(kids->objectAtIndex(i)));
        }
    }

    // Copia el estado completo de PlayerObject (GD 2.2091). Afterflow hace esto
    // porque copyAttributes() por si solo deja estado de slope/orb/portal del intento anterior.
    void copyState(PlayerObject* ghostPlayer, PlayerObject* realPlayer) {
        ghostPlayer->setVisible(false);
        ghostPlayer->resetTouchedRings(true);
        ghostPlayer->copyAttributes(realPlayer);
        ghostPlayer->m_playEffects = false;
        ghostPlayer->setScale(realPlayer->getScale());
        ghostPlayer->setContentSize(realPlayer->getContentSize());
        ghostPlayer->m_width = realPlayer->m_width;
        ghostPlayer->m_height = realPlayer->m_height;
        ghostPlayer->m_gravityMod = realPlayer->m_gravityMod;
        ghostPlayer->m_isOnGround = realPlayer->m_isOnGround;
        ghostPlayer->m_isUpsideDown = realPlayer->m_isUpsideDown;
        ghostPlayer->m_vehicleSize = realPlayer->m_vehicleSize;
        ghostPlayer->m_playerSpeed = realPlayer->m_playerSpeed;
        ghostPlayer->m_isDashing = realPlayer->m_isDashing;
        ghostPlayer->m_lastActivatedPortal = realPlayer->m_lastActivatedPortal;

        ghostPlayer->m_holdingButtons = realPlayer->m_holdingButtons;
        ghostPlayer->m_jumpBuffered = realPlayer->m_jumpBuffered;
        ghostPlayer->m_wasJumpBuffered = realPlayer->m_wasJumpBuffered;
        ghostPlayer->m_stateJumpBuffered = realPlayer->m_stateJumpBuffered;
        ghostPlayer->m_stateRingJump = realPlayer->m_stateRingJump;
        ghostPlayer->m_statePreJump = realPlayer->m_statePreJump;
        ghostPlayer->m_wasRobotJump = realPlayer->m_wasRobotJump;
        ghostPlayer->m_touchedRing = realPlayer->m_touchedRing;
        ghostPlayer->m_touchedPad = realPlayer->m_touchedPad;
        ghostPlayer->m_touchedGravityPortal = realPlayer->m_touchedGravityPortal;

        // Ring bookkeeping decides whether an orb can fire at all, so the ghost has to start from exactly
        // the same ring state as the real player:
        //  - m_usedRings holds the orbs that already fired, and PlayerObject::ringJump refuses to fire an
        //    orb whose id is in that set. Wiping it let the ghost jump orbs the real player already used.
        //  - m_touchingRings holds the orbs the player currently overlaps. PlayerObject::pushButton walks
        //    that list and re-jumps every ring in it, which is the click-orb boost. Without the real list
        //    the ghost never got that boost and had to fake a click instead.
        //  - m_touchedRings, m_hasEverHitRing, m_hasEverJumped and m_touchedCustomRing gate the same
        //    behaviour inside the game, so they are copied as well.
        ghostPlayer->m_usedRings = realPlayer->m_usedRings;
        ghostPlayer->m_touchedRings = realPlayer->m_touchedRings;
        ghostPlayer->m_hasEverHitRing = realPlayer->m_hasEverHitRing;
        ghostPlayer->m_hasEverJumped = realPlayer->m_hasEverJumped;
        ghostPlayer->m_touchedCustomRing = realPlayer->m_touchedCustomRing;
        if (ghostPlayer->m_touchingRings && realPlayer->m_touchingRings) {
            ghostPlayer->m_touchingRings->removeAllObjects();
            for (auto* ring : CCArrayExt<RingObject*>(realPlayer->m_touchingRings)) {
                ghostPlayer->m_touchingRings->addObject(ring);
            }
        }
        ghostPlayer->m_isShip = realPlayer->m_isShip;
        ghostPlayer->m_isBird = realPlayer->m_isBird;
        ghostPlayer->m_isBall = realPlayer->m_isBall;
        ghostPlayer->m_isDart = realPlayer->m_isDart;
        ghostPlayer->m_isRobot = realPlayer->m_isRobot;
        ghostPlayer->m_isSpider = realPlayer->m_isSpider;
        ghostPlayer->m_isSwing = realPlayer->m_isSwing;
        ghostPlayer->m_isGoingLeft = realPlayer->m_isGoingLeft;
        ghostPlayer->m_isSideways = realPlayer->m_isSideways;
        ghostPlayer->m_reverseSync = realPlayer->m_reverseSync;
        ghostPlayer->m_reverseCooldown = realPlayer->m_reverseCooldown;
        ghostPlayer->m_maybeReverseSpeed = realPlayer->m_maybeReverseSpeed;
        ghostPlayer->m_reverseSyncStep = realPlayer->m_reverseSyncStep;
        ghostPlayer->m_speedMultiplier = realPlayer->m_speedMultiplier;
        ghostPlayer->m_gravity = realPlayer->m_gravity;
        ghostPlayer->m_yStart = realPlayer->m_yStart;
        ghostPlayer->m_fixGravityBug = realPlayer->m_fixGravityBug;
        ghostPlayer->m_fixRobotJump = realPlayer->m_fixRobotJump;
        ghostPlayer->m_enable22Changes = realPlayer->m_enable22Changes;
        ghostPlayer->m_enableImpulseFix = realPlayer->m_enableImpulseFix;
        ghostPlayer->m_totalTime = realPlayer->m_totalTime;

        ghostPlayer->m_lastPosition = realPlayer->m_lastPosition;
        ghostPlayer->m_yVelocity = realPlayer->m_yVelocity;
        ghostPlayer->m_fallSpeed = realPlayer->m_fallSpeed;
        ghostPlayer->m_yVelocityBeforeSlope = realPlayer->m_yVelocityBeforeSlope;
        ghostPlayer->m_yVelocityRelated = realPlayer->m_yVelocityRelated;
        ghostPlayer->m_diagonalYStep = realPlayer->m_diagonalYStep;
        ghostPlayer->m_groundYVelocity = realPlayer->m_groundYVelocity;
        ghostPlayer->m_accelerationOrSpeed = realPlayer->m_accelerationOrSpeed;
        ghostPlayer->m_isAccelerating = realPlayer->m_isAccelerating;
        ghostPlayer->m_hasStartedFalling = realPlayer->m_hasStartedFalling;
        ghostPlayer->m_touchingGround = realPlayer->m_touchingGround;
        ghostPlayer->m_landedSinceFlip = realPlayer->m_landedSinceFlip;
        ghostPlayer->m_wasTouchingGround = realPlayer->m_wasTouchingGround;
        ghostPlayer->m_stateOnGround = realPlayer->m_stateOnGround;
        ghostPlayer->m_lastLandTime = realPlayer->m_lastLandTime;
        ghostPlayer->m_lastJumpTime = realPlayer->m_lastJumpTime;
        ghostPlayer->m_lastFlipTime = realPlayer->m_lastFlipTime;
        ghostPlayer->m_lastSpiderFlipTime = realPlayer->m_lastSpiderFlipTime;
        ghostPlayer->m_lastGroundedPos = realPlayer->m_lastGroundedPos;
        ghostPlayer->m_lastSlopeSnapOffset = realPlayer->m_lastSlopeSnapOffset;
        ghostPlayer->m_ringJumpedSincePress = realPlayer->m_ringJumpedSincePress;
        ghostPlayer->m_usedRingThisStep = realPlayer->m_usedRingThisStep;

        ghostPlayer->m_isOnSlope = realPlayer->m_isOnSlope;
        ghostPlayer->m_wasOnSlope = realPlayer->m_wasOnSlope;
        ghostPlayer->m_slopeVelocity = realPlayer->m_slopeVelocity;
        ghostPlayer->m_slopeResnapped = realPlayer->m_slopeResnapped;
        ghostPlayer->m_currentSlope = realPlayer->m_currentSlope;
        ghostPlayer->m_currentSlope2 = realPlayer->m_currentSlope2;
        ghostPlayer->m_currentPotentialSlope = realPlayer->m_currentPotentialSlope;
        ghostPlayer->m_isCollidingWithSlope = realPlayer->m_isCollidingWithSlope;
        ghostPlayer->m_collidingWithSlopeId = realPlayer->m_collidingWithSlopeId;
        ghostPlayer->m_slopeIsDownhill = realPlayer->m_slopeIsDownhill;
        ghostPlayer->m_slopeAngle = realPlayer->m_slopeAngle;
        ghostPlayer->m_slopeAngleRadians = realPlayer->m_slopeAngleRadians;
        ghostPlayer->m_slopeRotation = realPlayer->m_slopeRotation;
        ghostPlayer->m_currentSlopeYVelocity = realPlayer->m_currentSlopeYVelocity;
        ghostPlayer->m_isCurrentSlopeTop = realPlayer->m_isCurrentSlopeTop;
        ghostPlayer->m_slopeStartTime = realPlayer->m_slopeStartTime;
        ghostPlayer->m_slopeEndTime = realPlayer->m_slopeEndTime;
        ghostPlayer->m_slopeSlidingMaybeRotated = realPlayer->m_slopeSlidingMaybeRotated;
        ghostPlayer->m_stateDartSlide = realPlayer->m_stateDartSlide;

        // the rest of the 2.2091 player fields: ghosts persist between sims, so anything
        // not copied here starts every simulation from the previous attempt's leftovers
        // (slope snap state and reverse cooldowns are the ones that skew the first ticks)
        ghostPlayer->m_isSecondPlayer = realPlayer->m_isSecondPlayer;
        ghostPlayer->m_isDead = realPlayer->m_isDead;
        ghostPlayer->m_lastSlopeSnapY = realPlayer->m_lastSlopeSnapY;
        ghostPlayer->m_lastSlopeSnapAtFarEdge = realPlayer->m_lastSlopeSnapAtFarEdge;
        ghostPlayer->m_lastSlopeSnapAtNearEdge = realPlayer->m_lastSlopeSnapAtNearEdge;
        ghostPlayer->m_slopeCenterOffset = realPlayer->m_slopeCenterOffset;
        ghostPlayer->m_noPotentialSlope = realPlayer->m_noPotentialSlope;
        ghostPlayer->m_ballRollSpeed = realPlayer->m_ballRollSpeed;
        ghostPlayer->m_groundObjectMaterial = realPlayer->m_groundObjectMaterial;
        ghostPlayer->m_isRising = realPlayer->m_isRising;
        ghostPlayer->m_decelerationRamp = realPlayer->m_decelerationRamp;
        ghostPlayer->m_brokeBlockSincePress = realPlayer->m_brokeBlockSincePress;
        ghostPlayer->m_prevCollisionTop = realPlayer->m_prevCollisionTop;
        ghostPlayer->m_prevCollisionBottom = realPlayer->m_prevCollisionBottom;
        ghostPlayer->m_collidingWithLeft = realPlayer->m_collidingWithLeft;
        ghostPlayer->m_collidingWithRight = realPlayer->m_collidingWithRight;
        ghostPlayer->m_inputsLocked = realPlayer->m_inputsLocked;
        ghostPlayer->m_controlsDisabled = realPlayer->m_controlsDisabled;
        ghostPlayer->m_isLocked = realPlayer->m_isLocked;
        ghostPlayer->m_ignoreDamage = realPlayer->m_ignoreDamage;
        ghostPlayer->m_isOutOfBounds = realPlayer->m_isOutOfBounds;
        ghostPlayer->m_fallStartY = realPlayer->m_fallStartY;
        ghostPlayer->m_lastPortalPos = realPlayer->m_lastPortalPos;
        ghostPlayer->m_wasTeleported = realPlayer->m_wasTeleported;
        // (container fields like m_touchedForceIds / m_potentialSlopeMap /
        // m_playerFollowFloats are deliberately not copied: allocating them per
        // candidate sim measurably hitched input handling, and their sim impact
        // is speculative) checkpoint scalars: without these the ghost's interval check fires on its
        // first practice ticks (lastCheckpointTime=0 vs copied totalTime) — placement
        // itself is gated in the PlayerObject hook below, the scalars keep the rest
        // of the ghost's checkpoint logic reading the real player's state
        ghostPlayer->m_lastCheckpointTime = realPlayer->m_lastCheckpointTime;
        ghostPlayer->m_shouldTryPlacingCheckpoint = realPlayer->m_shouldTryPlacingCheckpoint;
        ghostPlayer->m_canPlaceCheckpoint = realPlayer->m_canPlaceCheckpoint;
        ghostPlayer->m_quickCheckpointMode = realPlayer->m_quickCheckpointMode;
        ghostPlayer->m_onFlyCheckpointTries = realPlayer->m_onFlyCheckpointTries;
        ghostPlayer->m_pendingCheckpoint = realPlayer->m_pendingCheckpoint;

        ghostPlayer->m_lastGroundObject = realPlayer->m_lastGroundObject;
        ghostPlayer->m_preLastGroundObject = realPlayer->m_preLastGroundObject;
        ghostPlayer->m_maybeLastGroundObject = realPlayer->m_maybeLastGroundObject;
        ghostPlayer->m_collidedObject = realPlayer->m_collidedObject;
        ghostPlayer->m_objectSnappedTo = realPlayer->m_objectSnappedTo;
        ghostPlayer->m_snapDistance = realPlayer->m_snapDistance;
        ghostPlayer->m_lastCollisionBottom = realPlayer->m_lastCollisionBottom;
        ghostPlayer->m_lastCollisionTop = realPlayer->m_lastCollisionTop;
        ghostPlayer->m_lastCollisionLeft = realPlayer->m_lastCollisionLeft;
        ghostPlayer->m_lastCollisionRight = realPlayer->m_lastCollisionRight;
        ghostPlayer->m_collidedTopMinY = realPlayer->m_collidedTopMinY;
        ghostPlayer->m_collidedBottomMaxY = realPlayer->m_collidedBottomMaxY;
        ghostPlayer->m_collidedLeftMaxX = realPlayer->m_collidedLeftMaxX;
        ghostPlayer->m_collidedRightMinX = realPlayer->m_collidedRightMinX;

        ghostPlayer->m_dashX = realPlayer->m_dashX;
        ghostPlayer->m_dashY = realPlayer->m_dashY;
        ghostPlayer->m_dashAngle = realPlayer->m_dashAngle;
        ghostPlayer->m_dashStartTime = realPlayer->m_dashStartTime;
        ghostPlayer->m_dashRing = realPlayer->m_dashRing;
        ghostPlayer->m_dashFireFrame = realPlayer->m_dashFireFrame;

        ghostPlayer->m_stateForce = realPlayer->m_stateForce;
        ghostPlayer->m_stateForceVector = realPlayer->m_stateForceVector;
        ghostPlayer->m_affectedByForces = realPlayer->m_affectedByForces;
        ghostPlayer->m_stateBoostX = realPlayer->m_stateBoostX;
        ghostPlayer->m_stateBoostY = realPlayer->m_stateBoostY;
        ghostPlayer->m_stateHitHead = realPlayer->m_stateHitHead;
        ghostPlayer->m_stateFlipGravity = realPlayer->m_stateFlipGravity;
        ghostPlayer->m_stateNoAutoJump = realPlayer->m_stateNoAutoJump;
        ghostPlayer->m_stateScale = realPlayer->m_stateScale;
        ghostPlayer->m_stateNoWallPush = realPlayer->m_stateNoWallPush;
    }

    // Vacia los registros de colision del fantasma entre ticks.
    template <class T>
    void clearLogs(T* p) {
        if constexpr (requires { p->m_collisionLogTop; }) {
            if (p->m_collisionLogTop) p->m_collisionLogTop->removeAllObjects();
        }
        if constexpr (requires { p->m_collisionLogBottom; }) {
            if (p->m_collisionLogBottom) p->m_collisionLogBottom->removeAllObjects();
        }
        if constexpr (requires { p->m_collisionLogLeft; }) {
            if (p->m_collisionLogLeft) p->m_collisionLogLeft->removeAllObjects();
        }
        if constexpr (requires { p->m_collisionLogRight; }) {
            if (p->m_collisionLogRight) p->m_collisionLogRight->removeAllObjects();
        }
    }

    template <class P>
    void applyButton(P* p, bool down) {
        if (down) {
            p->pushButton(PlayerButton::Jump);
        } else {
            p->releaseButton(PlayerButton::Jump);
        }
    }

    template <class L, class P>
    bool runCollisions(L* layer, P* player, float dt) {
        if constexpr (requires { layer->checkCollisions(player, dt, false); }) {
            layer->checkCollisions(player, dt, false);
            return true;
        } else {
            return false;
        }
    }

    template <class P, class L, class H>
    P* makePlayer(L* layer, H* parent) {
        if constexpr (requires { P::create(1, 1, layer, parent, true); }) {
            return P::create(1, 1, layer, parent, true);
        } else {
            return nullptr;
        }
    }

    // Envia un input "real" al juego saltandose el buffer.
    void inject(GJBaseGameLayer* pl, bool down) {
        auto& st = ib::S();
        st.injecting = true;
        st.prevDown = down;
        pl->handleButton(down, 1, st.lastIsP1);
        st.injecting = false;
    }

    // Effect objects are allowed to run during a ghost simulation, but their activation
    // flags must be rolled back before the next candidate (and before the real frame).
    // This mirrors Afterflow's object snapshot discipline without retaining transient
    // pointers between attempts.
    struct ObjectSnapshot {
        GameObject* object = nullptr;
        bool isActivated = false;
        EffectGameObject* effect = nullptr;
        bool effectActivated = false;
        bool byPlayer1 = false;
        bool byPlayer2 = false;
        bool animationTriggered = false;
    };
    std::vector<ObjectSnapshot> g_objectSnapshots;
    std::unordered_set<GameObject*> g_snapshottedObjects;
    std::unordered_set<GameObject*> g_usedEffects;

    void snapshotObject(GameObject* object) {
        if (!object || g_snapshottedObjects.contains(object)) return;
        g_snapshottedObjects.insert(object);
        ObjectSnapshot snap;
        snap.object = object;
        snap.isActivated = object->m_isActivated;
        if (auto* effect = typeinfo_cast<EffectGameObject*>(object)) {
            snap.effect = effect;
            snap.effectActivated = effect->m_activated;
            snap.byPlayer1 = effect->m_activatedByPlayer1;
            snap.byPlayer2 = effect->m_activatedByPlayer2;
            snap.animationTriggered = effect->m_animationTriggered;
        }
        g_objectSnapshots.push_back(snap);
    }

    void restoreObjects() {
        for (auto const& snap : g_objectSnapshots) {
            if (!snap.object) continue;
            snap.object->m_isActivated = snap.isActivated;
            if (snap.effect) {
                snap.effect->m_activated = snap.effectActivated;
                snap.effect->m_activatedByPlayer1 = snap.byPlayer1;
                snap.effect->m_activatedByPlayer2 = snap.byPlayer2;
                snap.effect->m_animationTriggered = snap.animationTriggered;
            }
        }
        g_objectSnapshots.clear();
        g_snapshottedObjects.clear();
        g_usedEffects.clear();
    }

    float speedPortalValue(int objectId) {
        switch (objectId) {
            case 200: return 0.7f;
            case 201: return 0.9f;
            case 202: return 1.1f;
            case 203: return 1.3f;
            case 1334: return 1.6f;
            default: return 0.f;
        }
    }

    // Simula `horizon` ticks despues de aplicar el input (`down`) en el tick `delay`.
    // Devuelve cuantos ticks sobrevive (horizon = sobrevive todo).
    //   info.abort    = murio ANTES de que el input se aplique (no tiene sentido retrasar)
    //   info.timedOut = se paso de `deadlineUs` (reloj en microsegundos): el resultado no vale
    int simulate(GJBaseGameLayer* pl, PlayerObject* p1, PlayerObject* p2, bool dual,
                 int delay, bool down, int horizon, std::int64_t deadlineUs, ib::SimInfo& info,
                 int turnAfterTicks = -1) {
        auto& st = ib::S();
        info = ib::SimInfo{};

        PlayerObject* g1 = st.ghost1;
        if (!g1 || st.simBroken || horizon <= 0) return horizon;
        PlayerObject* g2 = (dual && p2) ? st.ghost2 : nullptr;
        const std::int64_t simulationStartUs = IB_NOW_US();

        st.simulating = true;
        st.simDied = false;
        st.simHitPortal = false;
        g_usedEffects.clear();

        copyState(g1, p1);
        if (g2) copyState(g2, p2);

        // estado previo al input que se evalua (soltado si es un press, pulsado si es un release)
        applyButton(g1, st.prevDown);
        if (g2) applyButton(g2, st.prevDown);

        float dt = st.stepDt;
        if (!(dt > 0.001f && dt < 2.0f)) dt = 0.25f;

        // modos "hold" (wave / ufo / swing): no se usa el atajo de aterrizaje seguro
        bool holdMode = true;
        if (!flagDart(p1) && !flagBird(p1) && !flagSwing(p1) && !flagShip(p1)) {
            if (!dual || !p2) {
                holdMode = false;
            } else if (flagDart(p2) || flagBird(p2) || flagShip(p2)) {
                holdMode = true;
            } else {
                holdMode = flagSwing(p2) || flagShip(p2);
            }
        }

        const int total = horizon + delay;
        int after = 0;
        int airTicks = 0;
        int groundStreak = 0;
        bool died = false;
        int deathTick = 0;
        const std::int64_t loopStartUs = IB_NOW_US();

        for (int i = 0; i < total; ++i) {
            // Comprueba antes de hacer trabajo caro; como maximo se excede ~1 tick.
            if ((i & 1) == 0 && IB_NOW_US() >= deadlineUs) {
                info.timedOut = true;
                break;
            }
            if (i == delay) {
                applyButton(g1, down);
                if (g2) applyButton(g2, down);
            }
            // Optional Wave recovery probe: reverse the just-tested input after the
            // candidate's predicted crash margin, exactly like Afterflow's releaseAfterTicks.
            if (turnAfterTicks >= 0 && i == delay + turnAfterTicks) {
                applyButton(g1, !down);
                if (g2) applyButton(g2, !down);
            }

            const float stepDt = (i == 0) ? dt * st.firstStepScale : dt;
            g1->update(stepDt);
            g1->updateRotation(stepDt);
            if (g2) {
                g2->update(stepDt);
                g2->updateRotation(stepDt);
            }
            ++info.ticks;

            if (st.simDied) { died = true; deathTick = i; break; }
            if (st.simHitPortal) {
                if (i < delay) info.abort = true;
                break;
            }

            clearLogs(g1);
            if (!runCollisions(pl, g1, dt)) { st.simBroken = true; break; }
            if (st.simDied) { died = true; deathTick = i; break; }
            if (st.simHitPortal) {
                if (i < delay) info.abort = true;
                break;
            }

            if (g2) {
                clearLogs(g2);
                runCollisions(pl, g2, dt);
                if (st.simDied) { died = true; deathTick = i; break; }
                if (st.simHitPortal) {
                    if (i < delay) info.abort = true;
                    break;
                }
            }

            if (i < delay) continue;
            ++after;
            if (holdMode) continue;

            const bool ground2 = g2 ? flagGround(g2) : true;
            if (!flagGround(g1) || !ground2) {
                ++airTicks;
                groundStreak = 0;
            } else if (airTicks >= 6) {
                if (groundStreak > 2) { after = horizon; break; }   // salto completado a salvo
                ++groundStreak;
            }
        }

        if (died && deathTick < delay) info.abort = true;
        restoreObjects();
        st.simulating = false;

        // coste medido por tick (media movil): alimenta el horizonte adaptativo
        if (info.ticks >= 1) {
            const std::int64_t finishedUs = IB_NOW_US();
            const double loopCost = static_cast<double>(finishedUs - loopStartUs) / info.ticks;
            const double setupCost = static_cast<double>(std::max<std::int64_t>(0, loopStartUs - simulationStartUs));
            st.tickCostUs = std::clamp(0.70 * st.tickCostUs + 0.30 * loopCost, 1.0, 5000.0);
            st.setupCostUs = std::clamp(0.70 * st.setupCostUs + 0.30 * setupCost, 0.0, 5000.0);
        }

        // tras la primera simulacion ya existen todos los nodos del fantasma: a pausa
        if (!st.ghostsPaused && st.holder) {
            pauseTree(st.holder);
            st.ghostsPaused = true;
        }

        if (st.simBroken) {
            log::warn("[InputBuffer] GJBaseGameLayer::checkCollisions no disponible: simulacion desactivada");
            return horizon;
        }
        if (st.simHitPortal && !info.abort) return horizon;
        return after;
    }

    // Afterflow-style Wave evaluator: first test the candidate's survival window,
    // then test whether a short counter-input can escape the predicted crash.
    // `target` is deliberately bounded by the caller's adaptive horizon.
    int waveScore(GJBaseGameLayer* pl, PlayerObject* p1, PlayerObject* p2, bool dual,
                  int delay, bool down, int target, int horizon,
                  std::int64_t deadlineUs, ib::SimInfo& info, int predictedTurnTicks = -1) {
        int result = simulate(pl, p1, p2, dual, delay, down, target, deadlineUs, info);
        if (info.abort || info.timedOut || result >= target) return result;

        // Learn the player's usual press/release cadence. This is a speculative
        // counter-edge only; it never creates an automatic live touch.
        if (predictedTurnTicks > 0 && predictedTurnTicks < horizon && delay == 1) {
            ib::SimInfo cadenceInfo;
            const int cadenceResult = simulate(pl, p1, p2, dual, delay, down, target,
                                               deadlineUs, cadenceInfo, predictedTurnTicks);
            if (!cadenceInfo.abort && !cadenceInfo.timedOut && cadenceResult >= target) {
                info = cadenceInfo;
                return cadenceResult;
            }
            if (cadenceInfo.timedOut) { info = cadenceInfo; return result; }
        }

        constexpr int turnMargins[] = {4, 8, 12};
        constexpr int minTurnTicks = 6;
        constexpr int escapeTicks = 16;
        for (int margin : turnMargins) {
            const int turnTick = result - margin;
            if (turnTick < minTurnTicks) break;
            const int runLength = std::min(horizon, turnTick + escapeTicks);
            ib::SimInfo turnInfo;
            const int turned = simulate(pl, p1, p2, dual, delay, down, runLength,
                                        deadlineUs, turnInfo, turnTick);
            if (turnInfo.abort || turnInfo.timedOut) {
                info = turnInfo;
                return turned;
            }
            if (turned >= runLength) return target;
        }
        return result;
    }

}
}

// ---------------------------------------------------------------------------
//  Ciclo de vida de los fantasmas
// ---------------------------------------------------------------------------
namespace ib {

    void destroyGhosts() {
        auto& st = S();
        PlayerObject** slots[2] = {&st.ghost1, &st.ghost2};
        for (auto** slot : slots) {
            if (*slot) {
                (*slot)->removeFromParent();
                (*slot)->release();
                *slot = nullptr;
            }
        }
        if (st.holder) {
            st.holder->removeFromParent();
            st.holder->release();
            st.holder = nullptr;
        }
        st.ghostsPaused = false;
        resetRuntime();
    }

    void createGhosts(PlayLayer* pl) {
        destroyGhosts();
        auto& st = S();
        if (!pl || !pl->m_objectLayer) return;

        // Contenedor invisible: asi estelas/particulas del fantasma tampoco se ven.
        auto* holder = CCLayer::create();
        if (!holder) return;
        holder->setVisible(false);
        holder->retain();
        pl->m_objectLayer->addChild(holder);
        st.holder = holder;

        auto make = [&](PlayerObject*& out) {
            out = ibx::makePlayer<PlayerObject>(pl, holder);
            if (!out) return;
            out->retain();
            out->setPosition({0.f, 105.f});
            out->setVisible(false);
            holder->addChild(out);
        };
        make(st.ghost1);
        make(st.ghost2);

        // sin trabajo en reposo: particulas / animaciones de los fantasmas en pausa
        ibx::pauseTree(holder);

        if (!st.ghost1) {
            log::warn("[InputBuffer] no se pudo crear el jugador fantasma: el buffer queda inactivo");
        }
    }

}

// ---------------------------------------------------------------------------
//  Hooks: entrada (handleButton) y colisiones
// ---------------------------------------------------------------------------
class $modify(IBGameLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        auto& st = ib::S();

        if (st.simulating || st.injecting || button != 1) {
            return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }

        auto* pl = PlayLayer::get();
        if (!pl || static_cast<GJBaseGameLayer*>(pl) != static_cast<GJBaseGameLayer*>(this)) {
            return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }

        const bool dual = ibx::dualOn(pl) && pl->m_player2 != nullptr;

        if (!isPlayer1 && ibx::platformerLevel(pl)) {
            return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }

        st.lastIsP1 = isPlayer1;
        st.lastDown = down;

        if (!st.enabled) {
            st.prevDown = down;
            return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }

        PlayerObject* p1 = this->m_player1;
        PlayerObject* p2 = dual ? pl->m_player2 : nullptr;

        // La asistencia de nave solo existe en PRO. En las demas etapas,
        // y en dual mixto, la nave conserva el input original sin alteraciones.
        const bool p1Ship = p1 && ibx::flagShip(p1);
        const bool p2Ship = p2 && ibx::flagShip(p2);
        const bool anyShip = p1Ship || p2Ship;
        const bool shipAssist = st.stage == 0 && p1Ship && (!dual || p2Ship);
        if (!p1 || ibx::flagDead(p1) || (anyShip && !shipAssist)) {
            st.queuedInputs.clear();
            st.prevDown = down;
            return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }

        const bool p1Wave = ibx::flagDart(p1);
        const bool p1Robot = ibx::flagRobot(p1);
        const bool p2Wave = p2 && ibx::flagDart(p2);
        const bool anyWave = p1Wave || p2Wave;
        const float waveX = p1Wave ? p1->getPosition().x : (p2Wave ? p2->getPosition().x : p1->getPosition().x);
        const int waveSection = (st.targetLevel && anyWave) ? ibx::thinkingSpaceWaveSection(waveX) : -1;
        const bool targetWave = waveSection >= 0;
        const int lateTicks = targetWave ? ibx::recordWaveTiming(down, waveSection) : 0;
        const int predictedTurnTicks = (targetWave && st.timingPrediction)
            ? ibx::predictedOppositeTicks(down) : -1;

        const bool rapid = st.sinceInput < 8;
        const int rapidIndex = rapid ? st.rapidCount++ : (st.rapidCount = 0);
        st.sinceInput = 0;

        // If an earlier edge is waiting, preserve every opposite edge in order.
        if (!st.queuedInputs.empty()) {
            if (st.queuedInputs.back().isDown != down) {
                st.queuedInputs.push_back({st.queuedInputs.back().ticksRemaining + 1, down});
            }
            return;
        }

        bool mini = false;
        if (p1Wave) {
            mini = 1.0f > ibx::vehicleSize(p1);
            if (!mini && p2) mini = p2Wave && 1.0f > ibx::vehicleSize(p2);
        } else if (p2) {
            mini = p2Wave && 1.0f > ibx::vehicleSize(p2);
        }

        // In the six Wave sections of the fingerprinted level, stabilize rapid
        // taps by queueing the edge on the next physics update instead of falling
        // back to raw input. Other levels and modes retain the original behavior.
        if (rapid && rapidIndex >= 2 && anyWave) {
            if (targetWave && st.waveSpamStabilizer) {
                st.queuedInputs.push_back({0, down});
                return;
            }
            st.prevDown = down;
            return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }

        // que eventos se bufferizan: todo en wave; solo "press" en el resto (y release en robot)
        if (!p1Wave) {
            const bool p2WaveOnly = p2 && !p1Robot && p2Wave;
            if (!p2WaveOnly) {
                const bool robotAny = p1Robot || (p2 && ibx::flagRobot(p2));
                if (!down && !robotAny && !shipAssist) {
                    st.prevDown = false;
                    return GJBaseGameLayer::handleButton(down, button, isPlayer1);
                }
            }
        }

        const char* name = down ? "PRESS" : "RELEASE";
        const int baseH = anyWave ? (mini ? 50 : 65) : 130;
        const int maxDelay = shipAssist ? 1 : (anyWave ? st.limitWave : st.limitAll);

        // Match Afterflow's between-frame synchronization: if input arrives during
        // the real player update, simulate only the remaining fraction of this tick.
        float midTickFraction = 0.f;
        if (st.inRealUpdate && p1 && std::abs(st.tickDeltaX) > 0.01f) {
            midTickFraction = std::clamp((p1->getPosition().x - st.tickStartX) / st.tickDeltaX, 0.f, 0.999f);
        }
        st.firstStepScale = 1.f - midTickFraction;
        const int earlyTicks = midTickFraction > 0.f ? 1 : 0;
        struct FirstStepReset {
            ib::State& state;
            ~FirstStepReset() { state.firstStepScale = 1.f; }
        } firstStepReset{st};

        // --- PRO 40/20 (port del limite de etapa de Afterflow) ---
        // El limite es el maximo retraso que se puede probar, no un retraso fijo.
        // En Android la busqueda se mantiene dentro de un presupuesto medido y
        // reduce el horizonte segun el coste real de simulacion del dispositivo.
        const bool proStage = st.stage == 0;
        const std::int64_t t0 = IB_NOW_US();
        const std::int64_t budgetUs = static_cast<std::int64_t>(st.budgetMs) * 1000;
        // Afterflow uses a real per-click budget; do not force a 20 ms minimum
        // on Android because that would stall the render/input thread.
        const std::int64_t deadlineUs = budgetUs;
        const double usableUs = static_cast<double>(deadlineUs) * 0.72;

        // PRO follows Afterflow's 40/20 search granularity: every integer tick
        // is a candidate in every mode. Legacy stages keep the cheaper stepped scan.
        int candidateCount = 1; // includes the baseline simulation (delay 0)
        if (proStage || anyWave) {
            for (int d = 1; d <= maxDelay; ++d) ++candidateCount;
        } else {
            for (int d = 1; d <= maxDelay; d = ibx::nextDelay(d)) ++candidateCount;
        }
        // Full-width planning across all 40 candidates makes a mobile horizon collapse
        // to one tick even though Afterflow stops as soon as it finds a safe candidate.
        // Size the initial horizon for the first four candidates; the shared hard deadline
        // remains the authority and safely aborts if later candidates do not fit.
        const int planningCandidates = std::min(candidateCount, 4);
        int planningDelaySum = 0;
        if (proStage || anyWave) {
            for (int d = 1; d < planningCandidates; ++d) planningDelaySum += d;
        } else {
            int d = 1;
            for (int i = 1; i < planningCandidates && d <= maxDelay; ++i) {
                planningDelaySum += d;
                d = ibx::nextDelay(d);
            }
        }
        const double setupBudget = std::max(0.0, usableUs - planningCandidates * st.setupCostUs);
        const double estimatedTicks = setupBudget / std::max(1.0, st.tickCostUs);
        const int plannedH = static_cast<int>((estimatedTicks - planningDelaySum) / std::max(1, planningCandidates));
        const int horizon = std::clamp(plannedH, std::min(baseH, 1), baseH);
        const std::int64_t deadline = t0 + deadlineUs;

        ib::SimInfo info;
        const int f0 = ibx::simulate(pl, p1, p2, dual, 0, down, horizon, deadline, info);

        // sin tiempo para decidir, o el input inmediato ya sobrevive todo el horizonte
        if (info.timedOut || f0 >= horizon || maxDelay <= 0) {
            st.prevDown = down;
            return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }

        int found = 0;
        int foundRes = 0;
        bool giveUp = false;

        if (anyWave) {
            // Afterflow's Wave policy: test delays in ascending order, score each
            // candidate with a short counter-input escape probe, then prefer the
            // centre of a three-tick safe window when the budget permits.
            const int target = std::min(horizon, f0 + 12);
            for (int d = 1; d <= maxDelay; ++d) {
                if (IB_NOW_US() >= deadline) { giveUp = true; break; }
                const int r = ibx::waveScore(pl, p1, p2, dual, d, down, target, horizon, deadline, info, predictedTurnTicks);
                if (info.abort || info.timedOut) { giveUp = true; break; }
                if (r >= target) {
                    found = d;
                    foundRes = r;
                    if (d + 2 <= maxDelay) {
                        ib::SimInfo nextInfo, next2Info;
                        const int next = ibx::waveScore(pl, p1, p2, dual, d + 1, down, target, horizon, deadline, nextInfo, predictedTurnTicks);
                        if (nextInfo.abort || nextInfo.timedOut) { giveUp = true; break; }
                        const int next2 = ibx::waveScore(pl, p1, p2, dual, d + 2, down, target, horizon, deadline, next2Info, predictedTurnTicks);
                        if (next2Info.abort || next2Info.timedOut) { giveUp = true; break; }
                        if (next >= target && next2 >= target) {
                            found = d + 1;
                            foundRes = next;
                        }
                    }
                    break;
                }
            }
        } else if (shipAssist) {
            // Asistencia de nave muy conservadora: solo desplaza un tick si la
            // simulacion predice una mejora clara; nunca inventa pulsaciones.
            const int r = ibx::simulate(pl, p1, p2, dual, 1, down, horizon, deadline, info);
            if (info.abort || info.timedOut) giveUp = true;
            else if (r > f0 && r >= std::min(horizon, f0 + 4)) {
                found = 1;
                foundRes = r;
            }
        } else {
            const int target = std::min(horizon, f0 + 12);
            for (int d = 1; d <= maxDelay; d = (proStage ? d + 1 : ibx::nextDelay(d))) {
                if (IB_NOW_US() >= deadline) { giveUp = true; break; }
                const int r = ibx::simulate(pl, p1, p2, dual, d, down, horizon, deadline, info);
                if (info.abort || info.timedOut) { giveUp = true; break; }
                if (r >= target) { found = d; foundRes = r; break; }
            }
        }

        if (!giveUp && found > 0) {
            const int compensatedFound = (targetWave && st.lateCompensation && lateTicks > 0)
                ? std::max(0, found - lateTicks) : found;
            if (st.logSaves) {
                log::info("[InputBuffer] *** SAVED +{} TICKS (applied +{} after late-window compensation) {}! "
                          "(Frame0: {} -> Predicted: {}) [Limit: {} | horizon {} | {} us] ***",
                          found, compensatedFound, name, f0, foundRes, maxDelay, horizon,
                          static_cast<long long>(IB_NOW_US() - t0));
            }
            ib::onSaved(found);
            if (compensatedFound <= earlyTicks) {
                // Earliest possible action is now; physics cannot be rewound.
                st.prevDown = down;
                return GJBaseGameLayer::handleButton(down, button, isPlayer1);
            }
            st.queuedInputs.push_back({std::max(0, compensatedFound - earlyTicks), down});
            return;
        }

        st.prevDown = down;
        return GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    bool canBeActivatedByPlayer(PlayerObject* playerObject, EffectGameObject* effectObject) {
        auto& st = ib::S();
        if (st.simulating && effectObject &&
            (playerObject == st.ghost1 || playerObject == st.ghost2)) {
            // An effect may be activated only once per candidate simulation.
            // Snapshot before the first activation so the live level is restored
            // before the next delay is tested.
            if (!ibx::g_usedEffects.insert(effectObject).second) return false;
            ibx::snapshotObject(effectObject);
            return true;
        }
        return GJBaseGameLayer::canBeActivatedByPlayer(playerObject, effectObject);
    }

    // Durante la simulacion se conservan colisiones e interactuables, igual que Afterflow.
    void collisionCheckObjects(PlayerObject* player, std::vector<GameObject*>* objects, int count, float dt) {
        if (!ib::S().simulating || !objects) {
            return GJBaseGameLayer::collisionCheckObjects(player, objects, count, dt);
        }

        static std::vector<GameObject*> filtered;
        filtered.clear();

        const int n = std::min<int>(count, static_cast<int>(objects->size()));
        for (int i = 0; i < n; ++i) {
            GameObject* obj = (*objects)[i];
            if (!obj) continue;
            const auto bit = 1ull << static_cast<unsigned>(obj->m_objectType);
            if (bit & ibx::kPlainPadSnapshotMask) {
                ibx::snapshotObject(obj);
            }
            if (bit & (ibx::kCollMask | ibx::kInteractMask |
                       ibx::kModePortalMask | ibx::kSizePortalMask)) {
                filtered.push_back(obj);
            }
            // Portals are evaluated without firing their live trigger callback.
            // This mirrors Afterflow's explicit ghost-side portal handling.
            if ((bit & (ibx::kModePortalMask | ibx::kSizePortalMask)) != 0) {
                const CCRect playerRect = player->getObjectRect();
                if (playerRect.intersectsRect(obj->getObjectRect())) {
                    if (bit & ibx::kModePortalMask) {
                        ib::S().simHitPortal = true;
                    } else if (obj->m_objectType == GameObjectType::MiniSizePortal) {
                        if (player->m_vehicleSize >= 1.f) player->togglePlayerScale(true, true);
                    } else if (obj->m_objectType == GameObjectType::RegularSizePortal) {
                        if (player->m_vehicleSize < 1.f) player->togglePlayerScale(false, true);
                    }
                }
            }
            const float speed = ibx::speedPortalValue(obj->m_objectID);
            if (speed > 0.f && player->getObjectRect().intersectsRect(obj->getObjectRect())) {
                player->m_playerSpeed = speed;
            }
        }

        GJBaseGameLayer::collisionCheckObjects(player, &filtered, static_cast<int>(filtered.size()), dt);
    }
};

// ---------------------------------------------------------------------------
//  Hooks: jugador
// ---------------------------------------------------------------------------
class $modify(IBPlayer, PlayerObject) {
    void update(float dt) {
        auto& st = ib::S();
        PlayerObject* self = this;
        auto* pl = PlayLayer::get();

        if (!st.simulating) {
            if (pl && self == pl->m_player1) {

#ifdef GEODE_IS_WINDOWS
                // F6 = cambiar de etapa (en Android se usa el boton tactil)
                if (GetAsyncKeyState(0x75) & 1) {
                    ib::cycleStage();
                }
#endif

                if (st.enabled) {
                    if (st.sinceInput <= 998) ++st.sinceInput;

                    const bool dual = ibx::dualOn(pl) && pl->m_player2 != nullptr;

                    const bool p1Ship = ibx::flagShip(self);
                    const bool p2Ship = dual && ibx::flagShip(pl->m_player2);
                    const bool shipAssist = st.stage == 0 && p1Ship && (!dual || p2Ship);
                    if ((p1Ship || p2Ship) && !shipAssist) {
                        // En etapas distintas de PRO, nave = input crudo.
                        st.queuedInputs.clear();
                        const bool d = st.lastDown;
                        if (st.prevDown != d) ibx::inject(pl, d);
                    } else {
                        if (!st.queuedInputs.empty()) {
                            // Deliver due edges first, then age the remaining queue.
                            // This guarantees a queued press/release pair stays on
                            // separate physics updates even when the first delay is 0.
                            while (!st.queuedInputs.empty() && st.queuedInputs.front().ticksRemaining <= 0) {
                                const bool edge = st.queuedInputs.front().isDown;
                                st.queuedInputs.pop_front();
                                if (st.prevDown != edge) ibx::inject(pl, edge);
                            }
                            for (auto& queued : st.queuedInputs) {
                                if (queued.ticksRemaining > 0) --queued.ticksRemaining;
                            }
                        } else if (st.prevDown != st.lastDown) {
                            ibx::inject(pl, st.lastDown);
                        }
                    }
                }
            }
        }

        const bool isRealP1 = !st.simulating && pl && self == pl->m_player1;
        if (isRealP1) {
            st.tickStartX = getPosition().x;
            st.inRealUpdate = true;
        }
        PlayerObject::update(dt);
        if (isRealP1) {
            st.inRealUpdate = false;
            const float dx = getPosition().x - st.tickStartX;
            if (std::abs(dx) > 0.01f) st.tickDeltaX = dx;
            if (dt > 0.f) {
                const float average = st.stepDt;
                st.stepDt = (average > 0.f && std::abs(dt - average) < average * 0.3f)
                    ? average * 0.9f + dt * 0.1f : dt;
            }
        }
    }

    // --- efectos secundarios que se anulan mientras se simula ---
    void incrementJumps() {
        if (ib::S().simulating) return;
        PlayerObject::incrementJumps();
    }

    void playSpiderDashEffect(cocos2d::CCPoint from, cocos2d::CCPoint to) {
        if (ib::S().simulating) return;
        PlayerObject::playSpiderDashEffect(from, to);
    }
};

class $modify(IBHardStreak, HardStreak) {
    void addPoint(cocos2d::CCPoint point) {
        if (ib::S().simulating) return;
        HardStreak::addPoint(point);
    }
};

class $modify(IBGameObject, GameObject) {
    void playShineEffect() {
        if (ib::S().simulating) return;
        GameObject::playShineEffect();
    }
};

class $modify(IBRingObject, RingObject) {
    void spawnCircle() {
        if (ib::S().simulating) return;
        RingObject::spawnCircle();
    }
};

class $modify(IBEffectObject, EffectGameObject) {
    void triggerObject(GJBaseGameLayer* layer, int p1, std::vector<int> const* p2) {
        // Never execute a live trigger graph during a speculative ghost run.
        // The ghost-side collision hook handles mode/size/speed portals, while
        // EffectGameObject activation flags are snapshotted and restored.
        if (ib::S().simulating) return;
        EffectGameObject::triggerObject(layer, p1, p2);
    }
};

// ---------------------------------------------------------------------------
//  Hooks: PlayLayer
// ---------------------------------------------------------------------------
class $modify(IBPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        ib::createGhosts(this);
        ib::resetRuntime();
        auto& state = ib::S();
        state.targetLevel = ibx::isThinkingSpaceCopy(level);
        ibx::clearWaveTimingSamples(state);
        log::info("[InputBuffer] Thinking Space Wave profile: {}", state.targetLevel ? "matched" : "inactive");
        ib::attachHud(this);
        return true;
    }

    void onQuit() {
        PlayLayer::onQuit();
        ib::S().targetLevel = false;
        ib::destroyGhosts();
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        ib::resetRuntime();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        auto& st = ib::S();
        if (st.simulating && (player == st.ghost1 || player == st.ghost2)) {
            st.simDied = true;   // murio el fantasma: no se mata al jugador real
            return;
        }
        st.queuedInputs.clear();
        st.prevDown = false;
        st.rapidCount = 0;
        PlayLayer::destroyPlayer(player, object);
    }

    void playEndAnimationToPos(cocos2d::CCPoint pos) {
        if (ib::S().simulating) return;   // el fantasma no debe terminar el nivel
        PlayLayer::playEndAnimationToPos(pos);
    }
};
