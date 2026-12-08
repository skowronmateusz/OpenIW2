// The HUD of one frame (buildHud) and the parts it is assembled from, called in the order of their draws.
#pragma once
#include "client_state.h"

namespace iw2view {

// A row of a message window.
struct HudWindowRow { std::string text; uint64_t startNs, endNs; const ScreenMessage::Obit* obit = nullptr; };

// What one buildHud call shares between its parts.
struct HudFrame {
    const uint32_t w, h;
    const Camera& c;
    std::vector<Quad2D> out{};
    std::vector<Quad2D> front{};
    std::vector<Quad2D> scopeQuads{};
    size_t hudElemStart{};
    float sc{};
    float left43{};
    ui::ScrPlace place{};
    game::HitMarkerMode hitMode{};
    uint64_t now{};
    bool drawPausedOn{};
    bool mpHud{};
    bool fadeDrawn{};
};

void hudDrawWindow(ClientState& ctx, HudFrame& hf, const std::vector<HudWindowRow>& rows, float x, float yBottom, float pitch, const assets::Font& f,
                              const uint8_t base[4], float alignX, float charH = 12.0f, float glyphScale = 1.0f);
float hudFadeAlpha(ClientState& ctx, HudFrame& hf, int64_t touch, float dvarSeconds, int ticksMs);
void hudDrawScreenFade(ClientState& ctx, HudFrame& hf);
void hudScriptElements(ClientState& ctx, HudFrame& hf);
void hudWorldSprites(ClientState& ctx, HudFrame& hf);
void hudMessageWindows(ClientState& ctx, HudFrame& hf);
void hudCenterPrint(ClientState& ctx, HudFrame& hf);
void hudCrosshairNames(ClientState& ctx, HudFrame& hf);
void hudVote(ClientState& ctx, HudFrame& hf);
void hudSubtitles(ClientState& ctx, HudFrame& hf);
void hudScopeOverlay(ClientState& ctx, HudFrame& hf);
void hudCursorHint(ClientState& ctx, HudFrame& hf);
void hudDamage(ClientState& ctx, HudFrame& hf);
void hudUseHints(ClientState& ctx, HudFrame& hf);
void hudScoreboard(ClientState& ctx, HudFrame& hf);
void hudChat(ClientState& ctx, HudFrame& hf);
void hudObjectives(ClientState& ctx, HudFrame& hf);
void hudDeadQuote(ClientState& ctx, HudFrame& hf);
void hudCrosshair(ClientState& ctx, HudFrame& hf);
void hudGrenadeIndicator(ClientState& ctx, HudFrame& hf);
void hudHitMarker(ClientState& ctx, HudFrame& hf);
void hudTargetNames(ClientState& ctx, HudFrame& hf);
void hudWeaponInfo(ClientState& ctx, HudFrame& hf);
void hudHealth(ClientState& ctx, HudFrame& hf);
void hudStance(ClientState& ctx, HudFrame& hf);
void hudTank(ClientState& ctx, HudFrame& hf);
void hudCompass(ClientState& ctx, HudFrame& hf);
void hudMenuLayer(ClientState& ctx, HudFrame& hf);

} // namespace iw2view
