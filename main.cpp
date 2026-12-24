/*
    SPIN THE WHEEL - SFML 3.1.0 / Code::Blocks (MinGW 64-bit)
    ============================================================
    "Aesthetic" edition: white gradient background, glow rings, a polished
    pointer, a rounded glass side-panel with clickable buttons, a pulsing
    winner highlight, a big winner pop-up with confetti, and support for a
    nicer custom font.

    FEATURES
    --------
    1. Editable contestant list, entirely by CLICKING buttons:
         - "+ Add Contestant" button opens a little text box (type the name,
           then click the checkmark or press Enter to confirm, the X or Esc
           to cancel).
         - Each contestant row has its own small "x" button to remove that
           contestant, no matter where it sits in the list.
         - "Clear All" button wipes the whole list.
         - "SPIN THE WHEEL" button (or the Space bar) starts a spin.
    2. Fair spin -> lands on a random contestant.
    3. Rigged spin -> YOU choose which contestant number wins by pressing
       R, typing their number, and pressing Enter. The wheel still spins
       normally, but the final resting angle is mathematically forced to
       land on that slice. This control is intentionally NOT shown
       anywhere in the UI - it's a keyboard-only "hidden" feature.

    HOW THE RIGGING WORKS
    -------------------------------------------------------------
    The pointer is fixed at the TOP of the wheel (screen angle 0). Each
    contestant i owns a local (un-rotated) slice [i*segAngle, (i+1)*segAngle).
    Rotating the wheel by wheelRotation degrees means the slice under the
    pointer is local = (-wheelRotation) mod 360. To force contestant
    `target` to win we solve that backwards: aim the middle of its slice at
    the pointer, then add a few extra 360 degree turns purely for show.
    See computeRiggedFinalRotation().

    FONT
    ----
    For best looks, download the free Google Font "Poppins" (Bold + Regular)
    from https://fonts.google.com/specimen/Poppins and drop these two files
    next to your .exe:
        Poppins-Bold.ttf
        Poppins-Regular.ttf
    If they aren't found, the program automatically falls back to Arial
    (or whatever system font it can find), so it still runs either way.
*/

#include <SFML/Graphics.hpp>
#include <vector>
#include <string>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <sstream>
#include <optional>
#include <cstdint>
#include <algorithm>
#include "fonts.h"
#include "logos.h"
#include "background.h"
#include "cutouts.h"

const float PI = 3.14159265358979323846f;

const unsigned WINDOW_W = 1080;
const unsigned WINDOW_H = 760;

const sf::Vector2f WHEEL_CENTER(380.f, 390.f);
const float WHEEL_RADIUS = 300.f;

// Spin animation
const float SPIN_POP    = 1.07f;  // wheel size while spinning (1.0 = normal)
const float BEAT_SIZE   = 0.03f;  // how strong each heartbeat is
const float BEAT_GAP    = 0.10f;  // shortest time between beats, in seconds
const float BEAT_FADE   = 14.f;   // how fast a beat settles (bigger = snappier)

// Share of the screen height reserved for the logo strip at the bottom.
const float LOGO_STRIP = 0.12f;

sf::FloatRect exitButtonRect(sf::Vector2u screenSize)
{
    const float scale = std::min((float)screenSize.x / WINDOW_W,
                                 (float)screenSize.y / WINDOW_H);
    return sf::FloatRect(sf::Vector2f(20.f * scale, 20.f * scale),
                         sf::Vector2f(88.f * scale, 38.f * scale));
}

// Shared with the winner pop-up card AND its (screen-space) close-button
// hit test, so the two always agree on where the card actually is.
const float POPUP_CARD_W = 560.f;
const float POPUP_CARD_H = 320.f;

// Side panel geometry - shared between the layout calculator (used for
// mouse hit-testing) and the drawing code, so buttons are always exactly
// where they visually appear.
const float PANEL_X = 760.f;
const float PANEL_Y = 20.f;
const float PANEL_W = WINDOW_W - PANEL_X - 20.f;
const float PANEL_H = WINDOW_H - 40.f;

// ---------------------------------------------------------------------
// Palette (modern flat/vibrant tones, light theme)
// ---------------------------------------------------------------------
namespace Palette
{
    const sf::Color bgTop(255, 255, 255);
    const sf::Color bgBottom(238, 238, 245);
    const sf::Color panel(22, 22, 28, 250);
    const sf::Color panelBorder(70, 70, 85, 220);
    const sf::Color accent(124, 58, 237);       // deeper violet, reads well on white
    const sf::Color accentSoft(124, 58, 237, 60);
    const sf::Color gold(217, 119, 6);          // darkened amber, reads well on white
    const sf::Color textMain(245, 245, 250);
    const sf::Color textDim(110, 110, 125);
    const sf::Color danger(220, 38, 38);
    const sf::Color success(22, 163, 74);
    const sf::Color disabledGray(70, 70, 82);
    const sf::Color disabledText(140, 140, 152);

    // The winner pop-up card stays dark for contrast against the white
    // background, so it needs its own light text colors.
    const sf::Color cardText(245, 245, 250);
    const sf::Color cardTextDim(180, 180, 195);
    const sf::Color cardGold(250, 204, 21);

    const sf::Color slices[] = {
        sf::Color(23, 37, 84),   // navy
        sf::Color(250, 189, 47),   // warm yellow
        sf::Color(37, 83, 212),   // royal blue
        sf::Color(242, 95, 92),   // coral
        sf::Color(13, 128, 138),   // teal
        sf::Color(245, 140, 50),   // tangerine
        sf::Color(49, 62, 140),   // indigo
        sf::Color(232, 168, 20),   // gold
        sf::Color(30, 112, 190),   // ocean blue
        sf::Color(214, 69, 96),   // rose
        sf::Color(18, 100, 112),   // deep teal
        sf::Color(224, 108, 48)   // burnt orange
    };
    sf::Color slice(size_t i) { return slices[i % (sizeof(slices) / sizeof(slices[0]))]; }
}

// ---------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------
struct Contestant
{
    std::string name;
    sf::Color   color;
};

enum class AppState { IDLE, SPINNING, RESULT };
enum class InputMode { NONE, ADD_NAME, RIG_INDEX }; // RIG_INDEX is the hidden feature

struct Particle
{
    sf::Vector2f pos, vel;
    sf::Color color;
    float life, maxLife;
    float size;
    float rotation, rotSpeed;
};

// ---------------------------------------------------------------------
// Math / color helpers
// ---------------------------------------------------------------------
float toRad(float deg) { return deg * PI / 180.f; }

sf::Vector2f pointOnCircle(sf::Vector2f center, float localAngleDeg, float rotationDeg, float radius)
{
    float a = toRad(localAngleDeg + rotationDeg);
    return center + radius * sf::Vector2f(std::sin(a), -std::cos(a));
}

float wrap360(float deg)
{
    deg = std::fmod(deg, 360.f);
    if (deg < 0.f) deg += 360.f;
    return deg;
}

sf::Color withAlpha(sf::Color c, std::uint8_t a) { c.a = a; return c; }

sf::Color lighten(sf::Color c, float amount)
{
    auto up = [&](std::uint8_t v) { return (std::uint8_t)std::min(255.f, v + (255.f - v) * amount); };
    return sf::Color(up(c.r), up(c.g), up(c.b), c.a);
}

sf::Color darken(sf::Color c, float amount)
{
    auto down = [&](std::uint8_t v) { return (std::uint8_t)(v * (1.f - amount)); };
    return sf::Color(down(c.r), down(c.g), down(c.b), c.a);
}

// Builds a rounded-rectangle polygon (used for panel, card, and buttons)
sf::ConvexShape makeRoundedRect(sf::Vector2f pos, sf::Vector2f size, float radius)
{
    radius = std::min(radius, std::min(size.x, size.y) / 2.f);
    std::vector<sf::Vector2f> pts;
    const int STEP = 10; // degrees per arc segment

    struct Corner { float cx, cy, startDeg; };
    Corner corners[4] = {
        { pos.x + size.x - radius, pos.y + radius,          -90.f }, // top-right
        { pos.x + size.x - radius, pos.y + size.y - radius,   0.f }, // bottom-right
        { pos.x + radius,          pos.y + size.y - radius,  90.f }, // bottom-left
        { pos.x + radius,          pos.y + radius,           180.f } // top-left
    };

    for (auto& c : corners)
    {
        for (int a = 0; a <= 90; a += STEP)
        {
            float ang = toRad(c.startDeg + a);
            pts.push_back(sf::Vector2f(c.cx + radius * std::cos(ang), c.cy + radius * std::sin(ang)));
        }
    }

    sf::ConvexShape shape;
    shape.setPointCount(pts.size());
    for (size_t i = 0; i < pts.size(); ++i) shape.setPoint(i, pts[i]);
    return shape;
}

// Stretches the picture to cover the whole screen without distorting it
// (any excess is cropped evenly from the sides or the top and bottom).
void drawBackgroundImage(sf::RenderWindow& window, const sf::Texture& tex)
{
    const sf::Vector2f screen = window.getView().getSize();
    const float s = std::max(screen.x / tex.getSize().x, screen.y / tex.getSize().y);
    sf::Sprite sprite(tex);
    sprite.setScale(sf::Vector2f(s, s));
    sprite.setPosition(sf::Vector2f((screen.x - tex.getSize().x * s) / 2.f,
                                    (screen.y - tex.getSize().y * s) / 2.f));
    window.draw(sprite);
}

// Corner watermark settings.
const float WATERMARK_HEIGHT = 0.10f;  // fraction of screen height
const std::uint8_t WATERMARK_ALPHA = 80; // 0 = invisible, 255 = solid

// Draws a small, faded photo tucked into one corner of the screen.
void drawCorner(sf::RenderWindow& window, const sf::Texture& tex,
                bool rightSide, bool bottomSide)
{
    const sf::Vector2f screen = window.getView().getSize();
    const float s = screen.y * WATERMARK_HEIGHT / tex.getSize().y;
    const float w = tex.getSize().x * s;
    const float h = tex.getSize().y * s;
    const float margin = screen.y * 0.01f;

    sf::Sprite sprite(tex);
    sprite.setScale(sf::Vector2f(s, s));
    sprite.setPosition(sf::Vector2f(rightSide  ? screen.x - w - margin : margin,
                                    bottomSide ? screen.y - h          : margin));
    sprite.setColor(sf::Color(255, 255, 255, WATERMARK_ALPHA));
    window.draw(sprite);
}

// Draws the logos in one centered row inside the bottom strip (screen space).
void drawLogos(sf::RenderWindow& window, const std::vector<sf::Texture>& logos)
{
    const sf::Vector2f screen = window.getView().getSize();
    const float stripH = screen.y * LOGO_STRIP;
    const float logoH  = stripH * 0.96f;
    const float gap    = screen.x * 0.022f;

    float totalW = 0.f;
    for (const auto& tex : logos)
        totalW += logoH * tex.getSize().x / tex.getSize().y;

    // shrink everything together if the row is wider than the screen
    const float available = screen.x * 0.95f - gap * (logos.size() - 1);
    const float fit = std::min(1.f, available / totalW);

    float x = (screen.x - (totalW * fit + gap * (logos.size() - 1))) / 2.f;
    const float centerY = screen.y - stripH / 2.f;

    for (const auto& tex : logos)
    {
        const float s = logoH * fit / tex.getSize().y;
        sf::Sprite sprite(tex);
        sprite.setScale(sf::Vector2f(s, s));
        sprite.setPosition(sf::Vector2f(x, centerY - logoH * fit / 2.f));
        window.draw(sprite);
        x += tex.getSize().x * s + gap;
    }
}

// ---------------------------------------------------------------------
// Wheel drawing
// ---------------------------------------------------------------------
void drawGlowRings(sf::RenderWindow& window, float pulse)
{
    for (int i = 5; i >= 1; --i)
    {
        float r = WHEEL_RADIUS + 10.f + i * 9.f + pulse * 4.f;
        sf::CircleShape ring(r, 180);
        ring.setOrigin(sf::Vector2f(r, r));
        ring.setPosition(WHEEL_CENTER);
        ring.setFillColor(sf::Color::Transparent);
        ring.setOutlineThickness(2.f);
        std::uint8_t alpha = (std::uint8_t)(30 - i * 4);
        ring.setOutlineColor(withAlpha(sf::Color::White, (std::uint8_t)(alpha * 3)));
        window.draw(ring);
    }
}

void drawWheel(sf::RenderWindow& window, const std::vector<Contestant>& contestants,
               float wheelRotation, const sf::Font& fontBold, const sf::Font& fontRegular,
               int highlightIndex, float highlightPulse)
{
    // drop shadow
    sf::CircleShape shadow(WHEEL_RADIUS + 6.f, 180);
    shadow.setOrigin(sf::Vector2f(WHEEL_RADIUS + 6.f, WHEEL_RADIUS + 6.f));
    shadow.setPosition(WHEEL_CENTER + sf::Vector2f(0.f, 10.f));
    shadow.setFillColor(sf::Color(0, 0, 0, 90));
    window.draw(shadow);

    if (contestants.empty())
    {
        sf::CircleShape empty(WHEEL_RADIUS, 180);
        empty.setOrigin(sf::Vector2f(WHEEL_RADIUS, WHEEL_RADIUS));
        empty.setPosition(WHEEL_CENTER);
        empty.setFillColor(sf::Color(240, 240, 245));
        empty.setOutlineThickness(4.f);
        empty.setOutlineColor(sf::Color::White);
        window.draw(empty);

        sf::Text msg(fontRegular, "Add contestants to get started", 20);
        msg.setFillColor(Palette::textDim);
        sf::FloatRect b = msg.getLocalBounds();
        msg.setOrigin(sf::Vector2f(b.position.x + b.size.x / 2.f, b.position.y + b.size.y / 2.f));
        msg.setPosition(WHEEL_CENTER);
        window.draw(msg);
        return;
    }

    size_t n = contestants.size();
    float segAngle = 360.f / (float)n;
    const int SUBDIV_STEP = 4;

    for (size_t i = 0; i < n; ++i)
    {
        float startA = i * segAngle;
        float endA   = (i + 1) * segAngle;

        sf::ConvexShape wedge;
        std::vector<sf::Vector2f> pts;
        pts.push_back(WHEEL_CENTER);
        for (float a = startA; a < endA; a += SUBDIV_STEP)
            pts.push_back(pointOnCircle(WHEEL_CENTER, a, wheelRotation, WHEEL_RADIUS));
        pts.push_back(pointOnCircle(WHEEL_CENTER, endA, wheelRotation, WHEEL_RADIUS));

        wedge.setPointCount(pts.size());
        for (size_t k = 0; k < pts.size(); ++k)
            wedge.setPoint(k, pts[k]);

        sf::Color base = contestants[i].color;
        wedge.setFillColor(base);
        wedge.setOutlineThickness(2.f);
        wedge.setOutlineColor(sf::Color::White);
        window.draw(wedge);

        // subtle inner highlight sliver near the outer rim for a glossy feel
        sf::ConvexShape sheen;
        std::vector<sf::Vector2f> sheenPts;
        float sheenR = WHEEL_RADIUS * 0.97f;
        sheenPts.push_back(pointOnCircle(WHEEL_CENTER, startA, wheelRotation, WHEEL_RADIUS * 0.55f));
        for (float a = startA; a < endA; a += SUBDIV_STEP)
            sheenPts.push_back(pointOnCircle(WHEEL_CENTER, a, wheelRotation, sheenR));
        sheenPts.push_back(pointOnCircle(WHEEL_CENTER, endA, wheelRotation, sheenR));
        sheen.setPointCount(sheenPts.size());
        for (size_t k = 0; k < sheenPts.size(); ++k) sheen.setPoint(k, sheenPts[k]);
        sheen.setFillColor(withAlpha(lighten(base, 0.35f), 40));
        window.draw(sheen);

        // pulsing gold outline on the winning slice
        if ((int)i == highlightIndex)
        {
            sf::ConvexShape glowOutline = wedge;
            glowOutline.setFillColor(sf::Color::Transparent);
            glowOutline.setOutlineThickness(3.5f + highlightPulse * 2.5f);
            glowOutline.setOutlineColor(withAlpha(Palette::gold, (std::uint8_t)(180 + highlightPulse * 60)));
            window.draw(glowOutline);
        }
    }

    // Labels - auto-fit: shrink font to fit the slice, and if a name still
    // won't fit running around the wheel (too many contestants and/or a
    // long name), fall back to a radial orientation (reading from the hub
    // out to the rim) which has much more room to work with.
    for (size_t i = 0; i < n; ++i)
    {
        float mid = (i + 0.5f) * segAngle;
        float screenAngle = wrap360(mid + wheelRotation);
        const std::string& name = contestants[i].name;

        // --- try TANGENTIAL layout first (reads around the wheel) ---
        const float tangentialRadius = WHEEL_RADIUS * 0.64f;
        float arcWidthAvailable = 2.f * tangentialRadius * std::sin(toRad(segAngle) / 2.f) * 0.80f;

        unsigned bestTangSize = 0;
        for (unsigned size = 18; size >= 9; --size)
        {
            sf::Text probe(fontBold, name, size);
            float w = probe.getLocalBounds().size.x;
            if (w <= arcWidthAvailable) { bestTangSize = size; break; }
        }

        if (bestTangSize >= 10)
        {
            // Fits comfortably tangentially - use the classic around-the-wheel look.
            sf::Vector2f pos = pointOnCircle(WHEEL_CENTER, mid, wheelRotation, tangentialRadius);

            sf::Text label(fontBold, name, bestTangSize);
            label.setFillColor(sf::Color(255, 255, 255));
            label.setOutlineThickness(2.f);
            label.setOutlineColor(darken(contestants[i].color, 0.55f));
            sf::FloatRect b = label.getLocalBounds();
            label.setOrigin(sf::Vector2f(b.position.x + b.size.x / 2.f, b.position.y + b.size.y / 2.f));
            label.setPosition(pos);

            float textRot = screenAngle;
            if (screenAngle > 90.f && screenAngle < 270.f) textRot += 180.f;
            label.setRotation(sf::degrees(textRot));

            window.draw(label);
        }
        else
        {
            // Too crowded / too long: switch to RADIAL orientation, reading
            // outward from near the hub toward the rim, where there's a lot
            // more length to work with than the thin tangential arc.
            const float startRadius = WHEEL_RADIUS * 0.24f;
            const float radialLenAvailable = WHEEL_RADIUS * 0.90f - startRadius;

            unsigned bestRadSize = 9;
            for (unsigned size = 16; size >= 8; --size)
            {
                sf::Text probe(fontBold, name, size);
                float w = probe.getLocalBounds().size.x;
                if (w <= radialLenAvailable) { bestRadSize = size; break; }
            }

            sf::Vector2f startPos = pointOnCircle(WHEEL_CENTER, mid, wheelRotation, startRadius);

            sf::Text label(fontBold, name, bestRadSize);
            label.setFillColor(sf::Color(255, 255, 255));
            label.setOutlineThickness(1.5f);
            label.setOutlineColor(darken(contestants[i].color, 0.55f));
            sf::FloatRect b = label.getLocalBounds();
            // origin at the left edge, vertically centered, so the text
            // starts at startPos and reads outward toward the rim
            label.setOrigin(sf::Vector2f(b.position.x, b.position.y + b.size.y / 2.f));
            label.setPosition(startPos);
            label.setRotation(sf::degrees(screenAngle - 90.f));

            window.draw(label);
        }
    }

    // thin radial divider lines for polish
    for (size_t i = 0; i < n; ++i)
    {
        float a = i * segAngle;
        sf::Vertex line[2];
        line[0] = sf::Vertex{ WHEEL_CENTER, sf::Color(255, 255, 255, 230) };
        line[1] = sf::Vertex{ pointOnCircle(WHEEL_CENTER, a, wheelRotation, WHEEL_RADIUS), sf::Color(255, 255, 255, 230) };
        window.draw(line, 2, sf::PrimitiveType::Lines);
    }

    // Outer rim (double ring for a "casino wheel" look)
    sf::CircleShape rimOuter(WHEEL_RADIUS + 4.f, 180);
    rimOuter.setOrigin(sf::Vector2f(WHEEL_RADIUS + 4.f, WHEEL_RADIUS + 4.f));
    rimOuter.setPosition(WHEEL_CENTER);
    rimOuter.setFillColor(sf::Color::Transparent);
    rimOuter.setOutlineThickness(6.f);
    rimOuter.setOutlineColor(sf::Color::White);
    window.draw(rimOuter);

    sf::CircleShape rimInner(WHEEL_RADIUS - 2.f, 180);
    rimInner.setOrigin(sf::Vector2f(WHEEL_RADIUS - 2.f, WHEEL_RADIUS - 2.f));
    rimInner.setPosition(WHEEL_CENTER);
    rimInner.setFillColor(sf::Color::Transparent);
    rimInner.setOutlineThickness(2.f);
    rimInner.setOutlineColor(sf::Color(255, 255, 255, 110));
    window.draw(rimInner);

    // Hub (layered circles for a subtle 3D feel)
    sf::CircleShape hubOuter(28.f, 180);
    hubOuter.setOrigin(sf::Vector2f(28.f, 28.f));
    hubOuter.setPosition(WHEEL_CENTER);
    hubOuter.setFillColor(sf::Color::White);
    window.draw(hubOuter);

    sf::CircleShape hubInner(19.f, 180);
    hubInner.setOrigin(sf::Vector2f(19.f, 19.f));
    hubInner.setPosition(WHEEL_CENTER);
    hubInner.setFillColor(sf::Color(28, 28, 40));
    hubInner.setOutlineThickness(2.f);
    hubInner.setOutlineColor(sf::Color(255, 255, 255, 60));
    window.draw(hubInner);
}

void drawPointer(sf::RenderWindow& window)
{
    sf::Vector2f tip(WHEEL_CENTER.x, WHEEL_CENTER.y - WHEEL_RADIUS + 4.f);

    // shadow
    sf::ConvexShape shadowTri;
    shadowTri.setPointCount(3);
    shadowTri.setPoint(0, tip + sf::Vector2f(2.f, 2.f));
    shadowTri.setPoint(1, sf::Vector2f(tip.x - 20.f, tip.y - 40.f) + sf::Vector2f(2.f, 2.f));
    shadowTri.setPoint(2, sf::Vector2f(tip.x + 20.f, tip.y - 40.f) + sf::Vector2f(2.f, 2.f));
    shadowTri.setFillColor(sf::Color(0, 0, 0, 90));
    window.draw(shadowTri);

    sf::ConvexShape tri;
    tri.setPointCount(3);
    tri.setPoint(0, tip);
    tri.setPoint(1, sf::Vector2f(tip.x - 20.f, tip.y - 40.f));
    tri.setPoint(2, sf::Vector2f(tip.x + 20.f, tip.y - 40.f));
    tri.setFillColor(sf::Color(22, 22, 28));
    tri.setOutlineThickness(2.f);
    tri.setOutlineColor(sf::Color::White);
    window.draw(tri);

    sf::CircleShape knob(9.f);
    knob.setOrigin(sf::Vector2f(9.f, 9.f));
    knob.setPosition(sf::Vector2f(tip.x, tip.y - 40.f));
    knob.setFillColor(sf::Color::White);
    knob.setOutlineThickness(2.f);
    knob.setOutlineColor(sf::Color(22, 22, 28));
    window.draw(knob);
}

// ---------------------------------------------------------------------
// Confetti particle system
// ---------------------------------------------------------------------
void spawnConfetti(std::vector<Particle>& particles, sf::Vector2f origin)
{
    for (int i = 0; i < 140; ++i)
    {
        Particle p;
        float angle = toRad((float)(std::rand() % 360));
        float speed = 150.f + (std::rand() % 250);
        p.pos = origin;
        p.vel = sf::Vector2f(std::cos(angle) * speed, std::sin(angle) * speed - 220.f);
        p.color = Palette::slice(std::rand() % 12);
        p.maxLife = 1.6f + (std::rand() % 100) / 100.f;
        p.life = p.maxLife;
        p.size = 4.f + std::rand() % 5;
        p.rotation = (float)(std::rand() % 360);
        p.rotSpeed = -280.f + std::rand() % 560;
        particles.push_back(p);
    }
}

void updateAndDrawConfetti(sf::RenderWindow& window, std::vector<Particle>& particles, float dt)
{
    const float GRAVITY = 420.f;
    for (auto it = particles.begin(); it != particles.end(); )
    {
        it->vel.y += GRAVITY * dt;
        it->pos += it->vel * dt;
        it->rotation += it->rotSpeed * dt;
        it->life -= dt;

        if (it->life <= 0.f) { it = particles.erase(it); continue; }

        float alphaT = std::min(1.f, it->life / (it->maxLife * 0.4f));
        sf::RectangleShape rect(sf::Vector2f(it->size, it->size * 0.5f));
        rect.setOrigin(sf::Vector2f(it->size / 2.f, it->size * 0.25f));
        rect.setPosition(it->pos);
        rect.setRotation(sf::degrees(it->rotation));
        rect.setFillColor(withAlpha(it->color, (std::uint8_t)(255 * alphaT)));
        window.draw(rect);
        ++it;
    }
}

// ---------------------------------------------------------------------
// Winner pop-up
// ---------------------------------------------------------------------
float easeOutBack(float t)
{
    const float c1 = 1.70158f;
    const float c3 = c1 + 1.f;
    float tm1 = t - 1.f;
    return 1.f + c3 * tm1 * tm1 * tm1 + c1 * tm1 * tm1;
}

// Screen-space rect for the pop-up's little "x" close button, assuming the
// card is at (roughly) full scale. Shared by the drawer and the click test.
sf::FloatRect popupCloseButtonRect()
{
    return sf::FloatRect(
        sf::Vector2f(WINDOW_W / 2.f + POPUP_CARD_W / 2.f - 44.f, WINDOW_H / 2.f - POPUP_CARD_H / 2.f + 12.f),
        sf::Vector2f(30.f, 30.f));
}

float popupAnimationScale(float animT)
{
    return easeOutBack(std::min(1.f, animT / 0.55f));
}

sf::FloatRect popupRemoveButtonRect(float scale)
{
    return sf::FloatRect(
        sf::Vector2f(WINDOW_W / 2.f - 110.f * scale, WINDOW_H / 2.f + 100.f * scale),
        sf::Vector2f(220.f * scale, 42.f * scale));
}

// animT goes from 0 (just landed) to 1 (fully settled), driven by a timer
// in the caller. Draws a dimmed overlay + a big bouncy card announcing the
// winner, on top of everything else (including the confetti).
void drawWinnerPopup(sf::RenderWindow& window, const sf::Font& fontBold, const sf::Font& fontRegular,
                      const std::string& winnerName, bool wasRigged, float animT, sf::Vector2f mousePos)
{
    (void)wasRigged; // intentionally not shown anywhere in the UI

    float fadeT = std::min(1.f, animT / 0.5f);
    float scale = popupAnimationScale(animT);

    // Dim the entire display, including any space outside the scaled app view.
    const sf::View appView = window.getView();
    const sf::View screenView = window.getDefaultView();
    window.setView(screenView);
    sf::RectangleShape overlay(screenView.getSize());
    overlay.setFillColor(sf::Color(8, 8, 16, (std::uint8_t)(170 * fadeT)));
    window.draw(overlay);
    window.setView(appView);

    sf::Transform transform;
    transform.translate(sf::Vector2f(WINDOW_W / 2.f, WINDOW_H / 2.f));
    transform.scale(sf::Vector2f(scale, scale));
    sf::RenderStates states(transform);

    // card drop shadow
    sf::ConvexShape cardShadow = makeRoundedRect(sf::Vector2f(-POPUP_CARD_W / 2.f + 6.f, -POPUP_CARD_H / 2.f + 10.f),
                                                   sf::Vector2f(POPUP_CARD_W, POPUP_CARD_H), 28.f);
    cardShadow.setFillColor(sf::Color(0, 0, 0, 120));
    window.draw(cardShadow, states);

    // card body
    sf::ConvexShape card = makeRoundedRect(sf::Vector2f(-POPUP_CARD_W / 2.f, -POPUP_CARD_H / 2.f),
                                             sf::Vector2f(POPUP_CARD_W, POPUP_CARD_H), 28.f);
    card.setFillColor(sf::Color(30, 28, 44, 250));
    card.setOutlineThickness(4.f);
    card.setOutlineColor(Palette::cardGold);
    window.draw(card, states);

    // inner accent line
    sf::RectangleShape innerLine(sf::Vector2f(POPUP_CARD_W - 60.f, 2.f));
    innerLine.setOrigin(sf::Vector2f((POPUP_CARD_W - 60.f) / 2.f, 0.f));
    innerLine.setPosition(sf::Vector2f(0.f, -70.f));
    innerLine.setFillColor(withAlpha(Palette::accent, 150));
    window.draw(innerLine, states);

    auto centeredText = [&](const std::string& s, const sf::Font& font, unsigned size,
                             sf::Color color, float yPos, bool bold)
    {
        sf::Text t(font, s, size);
        if (bold) t.setStyle(sf::Text::Bold);
        t.setFillColor(color);
        sf::FloatRect b = t.getLocalBounds();
        t.setOrigin(sf::Vector2f(b.position.x + b.size.x / 2.f, b.position.y + b.size.y / 2.f));
        t.setPosition(sf::Vector2f(0.f, yPos));
        window.draw(t, states);
    };

    centeredText("* WE HAVE A WINNER *", fontBold, 20, Palette::cardGold, -118.f, true);

    // shrink the winner's name automatically if it's a long one
    unsigned nameSize = 46;
    for (unsigned size = 46; size >= 22; size -= 2)
    {
        sf::Text probe(fontBold, winnerName, size);
        if (probe.getLocalBounds().size.x <= POPUP_CARD_W - 80.f) { nameSize = size; break; }
        nameSize = size;
    }
    centeredText(winnerName, fontBold, nameSize, Palette::cardText, -8.f, true);

    centeredText("Spin again whenever you're ready", fontRegular, 15, Palette::cardTextDim, 72.f, false);

    sf::FloatRect removeRect(sf::Vector2f(-110.f, 100.f), sf::Vector2f(220.f, 42.f));
    bool removeHovered = popupRemoveButtonRect(scale).contains(mousePos);
    sf::ConvexShape removeButton = makeRoundedRect(removeRect.position, removeRect.size, 10.f);
    removeButton.setFillColor(removeHovered ? lighten(Palette::danger, 0.12f) : Palette::danger);
    window.draw(removeButton, states);

    sf::Text removeLabel(fontBold, "Remove", 16);
    removeLabel.setStyle(sf::Text::Bold);
    removeLabel.setFillColor(sf::Color::White);
    sf::FloatRect removeLabelBounds = removeLabel.getLocalBounds();
    removeLabel.setOrigin(sf::Vector2f(removeLabelBounds.position.x + removeLabelBounds.size.x / 2.f,
                                       removeLabelBounds.position.y + removeLabelBounds.size.y / 2.f));
    removeLabel.setPosition(removeRect.position + removeRect.size / 2.f);
    window.draw(removeLabel, states);

    // little round "x" close button, top-right of the card, in screen space
    // (matches popupCloseButtonRect(), used for the click test)
    sf::FloatRect closeRect = popupCloseButtonRect();
    bool hovered = closeRect.contains(mousePos);
    sf::CircleShape closeBtn(15.f);
    closeBtn.setOrigin(sf::Vector2f(15.f, 15.f));
    closeBtn.setPosition(sf::Vector2f(closeRect.position.x + 15.f, closeRect.position.y + 15.f));
    closeBtn.setFillColor(hovered ? sf::Color(70, 68, 84) : sf::Color(50, 48, 64));
    closeBtn.setOutlineThickness(1.5f);
    closeBtn.setOutlineColor(Palette::cardTextDim);
    window.draw(closeBtn);

    sf::Text xMark(fontBold, "x", 16);
    xMark.setFillColor(Palette::cardText);
    sf::FloatRect xb = xMark.getLocalBounds();
    xMark.setOrigin(sf::Vector2f(xb.position.x + xb.size.x / 2.f, xb.position.y + xb.size.y / 2.f));
    xMark.setPosition(sf::Vector2f(closeRect.position.x + 15.f, closeRect.position.y + 15.f));
    window.draw(xMark);
}

// ---------------------------------------------------------------------
// Winner / rigging logic
// ---------------------------------------------------------------------
int winningIndexForRotation(float wheelRotation, size_t n)
{
    if (n == 0) return -1;
    float segAngle = 360.f / (float)n;
    float localAngleAtTop = wrap360(-wheelRotation);
    int idx = (int)(localAngleAtTop / segAngle);
    if (idx >= (int)n) idx = (int)n - 1;
    return idx;
}

float computeRiggedFinalRotation(float currentRotation, size_t n, int targetIndex, int extraSpins)
{
    float segAngle = 360.f / (float)n;
    float desiredLocalAngle = targetIndex * segAngle + segAngle / 2.f;
    float requiredRotationMod360 = wrap360(-desiredLocalAngle);

    float currentBase = currentRotation - std::fmod(currentRotation, 360.f);
    float finalRotation = currentBase + requiredRotationMod360 + 360.f * extraSpins;

    while (finalRotation <= currentRotation)
        finalRotation += 360.f;

    return finalRotation;
}

float computeFairFinalRotation(float currentRotation, int extraSpins)
{
    float randomOffset = (float)(std::rand() % 36000) / 100.f;
    return currentRotation + 360.f * extraSpins + randomOffset;
}

float easeOutCubic(float t)
{
    float f = 1.f - t;
    return 1.f - f * f * f;
}

// ---------------------------------------------------------------------
// Clickable button UI
// ---------------------------------------------------------------------

// Draws a rounded, clickable-looking button with centered label text.
// `filled` = solid color pill (primary actions); false = ghost/outline style
// (secondary actions like Clear All). Handles its own hover/disabled look.
void drawButton(sf::RenderWindow& window, const sf::Font& font, const sf::FloatRect& rect,
                const std::string& label, sf::Color color, bool hovered, bool disabled,
                bool filled, unsigned fontSize = 15)
{
    float radius = std::min(12.f, rect.size.y / 2.f);
    sf::ConvexShape shape = makeRoundedRect(rect.position, rect.size, radius);

    sf::Color textColor;
    if (disabled)
    {
        shape.setFillColor(filled ? Palette::disabledGray : sf::Color::Transparent);
        shape.setOutlineThickness(filled ? 0.f : 1.5f);
        shape.setOutlineColor(Palette::disabledGray);
        textColor = Palette::disabledText;
    }
    else if (filled)
    {
        const bool white = (color == sf::Color::White);
        shape.setFillColor(!hovered ? color : white ? darken(color, 0.15f) : lighten(color, 0.12f));
        shape.setOutlineThickness(0.f);
        textColor = white ? sf::Color(22, 22, 28) : sf::Color::White;
    }
    else
    {
        shape.setFillColor(hovered ? withAlpha(color, 30) : sf::Color::Transparent);
        shape.setOutlineThickness(1.5f);
        shape.setOutlineColor(color);
        textColor = color;
    }
    window.draw(shape);

    sf::Text t(font, label, fontSize);
    t.setStyle(sf::Text::Bold);
    t.setFillColor(textColor);
    sf::FloatRect b = t.getLocalBounds();
    t.setOrigin(sf::Vector2f(b.position.x + b.size.x / 2.f, b.position.y + b.size.y / 2.f));
    t.setPosition(rect.position + rect.size / 2.f);
    window.draw(t);
}

// Small square icon button (used for the per-row delete "x" and the
// confirm/cancel buttons next to the add-contestant text box).
void drawIconButton(sf::RenderWindow& window, const sf::Font& font, const sf::FloatRect& rect,
                    const std::string& icon, sf::Color color, bool hovered)
{
    float radius = std::min(8.f, rect.size.y / 2.f);
    sf::ConvexShape shape = makeRoundedRect(rect.position, rect.size, radius);
    shape.setFillColor(hovered ? withAlpha(color, 55) : withAlpha(color, 30));
    shape.setOutlineThickness(1.2f);
    shape.setOutlineColor(color);
    window.draw(shape);

    sf::Text t(font, icon, (unsigned)(rect.size.y * 0.55f));
    t.setStyle(sf::Text::Bold);
    t.setFillColor(color);
    sf::FloatRect b = t.getLocalBounds();
    t.setOrigin(sf::Vector2f(b.position.x + b.size.x / 2.f, b.position.y + b.size.y / 2.f));
    t.setPosition(rect.position + rect.size / 2.f);
    window.draw(t);
}

// All the clickable areas in the side panel for the current frame, computed
// once up front so mouse clicks and the actual drawing always agree.
struct PanelLayout
{
    sf::FloatRect spinBtn;

    bool addModeActive = false;
    sf::FloatRect addBtn;      // valid when !addModeActive
    sf::FloatRect inputBox;    // valid when addModeActive
    sf::FloatRect confirmBtn;  // valid when addModeActive
    sf::FloatRect cancelBtn;   // valid when addModeActive

    float listStartY = 0.f;
    std::vector<sf::FloatRect> rowRects;
    std::vector<sf::FloatRect> deleteBtns;

    sf::FloatRect clearBtn;
    bool hasClearBtn = false;
};

PanelLayout computePanelLayout(size_t contestantCount, bool addModeActive)
{
    PanelLayout L;
    float innerX = PANEL_X + 16.f;
    float innerW = PANEL_W - 32.f;
    float y = PANEL_Y + 16.f;

    L.spinBtn = sf::FloatRect(sf::Vector2f(innerX, y), sf::Vector2f(innerW, 50.f));
    y += 50.f + 16.f;

    L.addModeActive = addModeActive;
    if (addModeActive)
    {
        float btnSize = 32.f;
        float boxW = innerW - (btnSize + 8.f) * 2.f;
        L.inputBox = sf::FloatRect(sf::Vector2f(innerX, y), sf::Vector2f(boxW, 36.f));
        L.confirmBtn = sf::FloatRect(sf::Vector2f(innerX + boxW + 8.f, y + 2.f), sf::Vector2f(btnSize, btnSize));
        L.cancelBtn = sf::FloatRect(sf::Vector2f(innerX + boxW + 8.f + btnSize + 8.f, y + 2.f), sf::Vector2f(btnSize, btnSize));
        y += 36.f + 16.f;
    }
    else
    {
        L.addBtn = sf::FloatRect(sf::Vector2f(innerX, y), sf::Vector2f(innerW, 42.f));
        y += 42.f + 16.f;
    }

    y += 24.f; // room for the "CONTESTANTS" header, drawn separately
    L.listStartY = y;

    for (size_t i = 0; i < contestantCount; ++i)
    {
        L.rowRects.push_back(sf::FloatRect(sf::Vector2f(innerX, y), sf::Vector2f(innerW, 28.f)));
        L.deleteBtns.push_back(sf::FloatRect(sf::Vector2f(innerX + innerW - 24.f, y + 2.f), sf::Vector2f(22.f, 22.f)));
        y += 28.f + 6.f;
    }

    if (contestantCount > 0)
    {
        y += 8.f;
        L.clearBtn = sf::FloatRect(sf::Vector2f(innerX, y), sf::Vector2f(innerW, 38.f));
        L.hasClearBtn = true;
    }

    return L;
}

// ---------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------
int main()
{
    std::srand((unsigned)std::time(nullptr));

    sf::ContextSettings settings;
    settings.antiAliasingLevel = 8;

    const sf::VideoMode desktopMode = sf::VideoMode::getDesktopMode();
    sf::RenderWindow window(desktopMode, "Spin The Wheel",
                             sf::Style::Default, sf::State::Fullscreen, settings);

    sf::View appView(sf::FloatRect(sf::Vector2f(0.f, 0.f),
                                   sf::Vector2f((float)WINDOW_W, (float)WINDOW_H)));
    const float designAspect = (float)WINDOW_W / (float)WINDOW_H;
    // the app is fitted into the area ABOVE the logo strip
    const float screenAspect = (float)desktopMode.size.x / (desktopMode.size.y * (1.f - LOGO_STRIP));
    sf::FloatRect viewport(sf::Vector2f(0.f, 0.f), sf::Vector2f(1.f, 1.f));
    if (screenAspect > designAspect)
    {
        viewport.size.x = designAspect / screenAspect;
        viewport.position.x = (1.f - viewport.size.x) / 2.f;
    }
    else
    {
        viewport.size.y = screenAspect / designAspect;
        viewport.position.y = (1.f - viewport.size.y) / 2.f;
    }
    viewport.position.y *= 1.f - LOGO_STRIP;
    viewport.size.y     *= 1.f - LOGO_STRIP;
    appView.setViewport(viewport);
    window.setView(appView);
    window.setFramerateLimit(60);

    sf::Font fontBold, fontRegular;
    if (!fontBold.openFromMemory(poppinsBold, sizeof(poppinsBold)) ||
    !fontRegular.openFromMemory(poppinsRegular, sizeof(poppinsRegular)))
    return 1;

    sf::Texture background;
    if (!background.loadFromMemory(bgImage, sizeof(bgImage)))
        return 1;
    background.setSmooth(true);

    sf::Texture leftPhoto, starPhoto, topPhoto;
    if (!leftPhoto.loadFromMemory(cutLeft, sizeof(cutLeft)) ||
        !starPhoto.loadFromMemory(cutStar, sizeof(cutStar)) ||
        !topPhoto.loadFromMemory(cutTop, sizeof(cutTop)))
        return 1;
    leftPhoto.setSmooth(true);
    starPhoto.setSmooth(true);
    topPhoto.setSmooth(true);

    // Logos, left to right. Reorder these lines to reorder the logos.
    std::vector<sf::Texture> logos(5);
    if (!logos[0].loadFromMemory(logoBuklod, sizeof(logoBuklod)) ||
        !logos[1].loadFromMemory(logoBinhi,  sizeof(logoBinhi))  ||
        !logos[2].loadFromMemory(logoCfo,    sizeof(logoCfo))    ||
        !logos[3].loadFromMemory(logoKadiwa, sizeof(logoKadiwa)) ||
        !logos[4].loadFromMemory(logoPnk,    sizeof(logoPnk)))
        return 1;
    for (auto& tex : logos)
    {
        tex.setSmooth(true);
        (void)tex.generateMipmap(); // cleaner edges when scaled down
    }

    std::vector<Contestant> contestants = {
        {"Alice",   Palette::slice(0)},
        {"Bob",     Palette::slice(1)},
        {"Charlie", Palette::slice(2)},
        {"Diana",   Palette::slice(3)},
        {"Ethan",   Palette::slice(4)},
        {"Fiona",   Palette::slice(5)}
    };

    AppState  state = AppState::IDLE;
    float popScale = 1.f;     // current wheel size
    float popVelocity = 0.f;  // gives the pop a little bounce
    float beat = 0.f;         // strength of the current beat, 0 to 1
    float beatCooldown = 0.f;
    int lastPointed = -1;     // contestant under the arrow on the last frame
    InputMode inputMode = InputMode::NONE;
    std::string inputBuffer;

    float wheelRotation   = 0.f;
    float spinStartRot    = 0.f;
    float spinTargetRot   = 0.f;
    float spinTimer       = 0.f;
    const float SPIN_DURATION = 4.5f;

    int   winnerIndex = -1;
    bool  wasRigged    = false;
    int   pendingRigTarget = -1;

    std::vector<Particle> particles;
    bool confettiSpawned = false;
    float clockTime = 0.f;
    float resultTimer = 0.f;

    sf::Clock clock;

    // Starts a spin (fair, or rigged if pendingRigTarget is set). Shared by
    // both the Space-bar shortcut and the "SPIN THE WHEEL" button.
    auto startSpin = [&]()
    {
        spinStartRot = wheelRotation;
        int extraSpins = 5 + std::rand() % 4;

        if (pendingRigTarget >= 0 && pendingRigTarget < (int)contestants.size())
        {
            spinTargetRot = computeRiggedFinalRotation(wheelRotation, contestants.size(),
                                                        pendingRigTarget, extraSpins);
            wasRigged = true;
        }
        else
        {
            spinTargetRot = computeFairFinalRotation(wheelRotation, extraSpins);
            wasRigged = false;
        }

        pendingRigTarget = -1;
        spinTimer = 0.f;
        resultTimer = 0.f;
        state = AppState::SPINNING;
        confettiSpawned = false;
        particles.clear();
    };

    // Confirms whatever name is currently typed into the add-contestant box.
    auto confirmAddName = [&]()
    {
        if (!inputBuffer.empty())
        {
            contestants.push_back({ inputBuffer, Palette::slice(contestants.size()) });
            inputBuffer.clear();
        }
        inputMode = InputMode::NONE;
    };

    while (window.isOpen())
    {
        float dt = clock.restart().asSeconds();
        clockTime += dt;

        sf::Vector2f mousePos = window.mapPixelToCoords(sf::Mouse::getPosition(window));
        const sf::Vector2i mousePixel = sf::Mouse::getPosition(window);
        const sf::FloatRect exitRect = exitButtonRect(window.getSize());
        const unsigned exitFontSize = (unsigned)(14.f * exitRect.size.y / 38.f);

        // Compute this frame's clickable layout up front so event handling
        // and drawing always agree on exactly where each button is.
        PanelLayout ui = computePanelLayout(contestants.size(), inputMode == InputMode::ADD_NAME);

        while (const std::optional event = window.pollEvent())
        {
            if (event->is<sf::Event::Closed>())
                window.close();

            // ---- Typing a contestant name ----
            if (inputMode == InputMode::ADD_NAME)
            {
                if (const auto* textEntered = event->getIf<sf::Event::TextEntered>())
                {
                    if (textEntered->unicode == 8) { if (!inputBuffer.empty()) inputBuffer.pop_back(); }
                    else if (textEntered->unicode == 13) { confirmAddName(); }
                    else if (textEntered->unicode < 128 && textEntered->unicode >= 32)
                    {
                        if (inputBuffer.size() < 20) inputBuffer += (char)textEntered->unicode;
                    }
                }
            }
            // ---- Hidden rig-target typing (keyboard only, no UI trace) ----
            else if (inputMode == InputMode::RIG_INDEX)
            {
                if (const auto* textEntered = event->getIf<sf::Event::TextEntered>())
                {
                    if (textEntered->unicode == 8) { if (!inputBuffer.empty()) inputBuffer.pop_back(); }
                    else if (textEntered->unicode == 13)
                    {
                        if (!inputBuffer.empty() && !contestants.empty())
                        {
                            int idx = std::atoi(inputBuffer.c_str()) - 1;
                            if (idx >= 0 && idx < (int)contestants.size()) pendingRigTarget = idx;
                            inputBuffer.clear();
                            inputMode = InputMode::NONE;
                        }
                    }
                    else if (textEntered->unicode >= '0' && textEntered->unicode <= '9')
                    {
                        if (inputBuffer.size() < 3) inputBuffer += (char)textEntered->unicode;
                    }
                }
            }

            if (const auto* keyPressed = event->getIf<sf::Event::KeyPressed>())
            {
                using Key = sf::Keyboard::Key;

                if (keyPressed->code == Key::Escape)
                {
                    inputMode = InputMode::NONE;
                    inputBuffer.clear();
                    if (state == AppState::RESULT)
                        state = AppState::IDLE; // close the winner popup without spinning again
                }
                else if (keyPressed->code == Key::R && inputMode == InputMode::NONE
                         && state != AppState::SPINNING && !contestants.empty())
                {
                    // hidden: rig the next spin by contestant number
                    inputMode = InputMode::RIG_INDEX; inputBuffer.clear();
                }
                else if (keyPressed->code == Key::Space && inputMode == InputMode::NONE
                         && state != AppState::SPINNING && !contestants.empty())
                {
                    startSpin();
                }
            }

            // ---- Mouse clicks on the panel's buttons ----
            if (const auto* mb = event->getIf<sf::Event::MouseButtonPressed>())
            {
                if (mb->button == sf::Mouse::Button::Left)
                {
                    sf::Vector2f click = window.mapPixelToCoords(mb->position);
                    sf::Vector2f screenClick((float)mb->position.x, (float)mb->position.y);

                    if (exitRect.contains(screenClick))
                    {
                        window.close();
                    }
                    else if (state == AppState::RESULT
                             && winnerIndex >= 0 && winnerIndex < (int)contestants.size()
                             && popupRemoveButtonRect(popupAnimationScale(resultTimer)).contains(click))
                    {
                        contestants.erase(contestants.begin() + winnerIndex);
                        winnerIndex = -1;
                        pendingRigTarget = -1;
                        wasRigged = false;
                        state = AppState::IDLE;
                        resultTimer = 0.f;
                        confettiSpawned = false;
                        particles.clear();
                    }
                    else if (state == AppState::RESULT && popupCloseButtonRect().contains(click))
                    {
                        state = AppState::IDLE;
                    }
                    else if (inputMode == InputMode::ADD_NAME)
                    {
                        if (ui.confirmBtn.contains(click)) confirmAddName();
                        else if (ui.cancelBtn.contains(click)) { inputMode = InputMode::NONE; inputBuffer.clear(); }
                    }
                    else if (inputMode == InputMode::NONE)
                    {
                        if (ui.spinBtn.contains(click) && state != AppState::SPINNING && !contestants.empty())
                        {
                            startSpin();
                        }
                        else if (ui.addBtn.contains(click))
                        {
                            inputMode = InputMode::ADD_NAME;
                            inputBuffer.clear();
                        }
                        else if (ui.hasClearBtn && ui.clearBtn.contains(click) && state != AppState::SPINNING)
                        {
                            contestants.clear();
                            pendingRigTarget = -1;
                            winnerIndex = -1;
                            wasRigged = false;
                            state = AppState::IDLE;
                            resultTimer = 0.f;
                            confettiSpawned = false;
                            particles.clear();
                        }
                        else if (state != AppState::SPINNING)
                        {
                            for (size_t i = 0; i < ui.deleteBtns.size(); ++i)
                            {
                                if (ui.deleteBtns[i].contains(click))
                                {
                                    contestants.erase(contestants.begin() + i);
                                    pendingRigTarget = -1; // indices may have shifted
                                    winnerIndex = -1;
                                    if (contestants.empty())
                                    {
                                        state = AppState::IDLE;
                                        resultTimer = 0.f;
                                        confettiSpawned = false;
                                        particles.clear();
                                    }
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }

        // Events may have changed the contestant count or input mode.
        ui = computePanelLayout(contestants.size(), inputMode == InputMode::ADD_NAME);

        if (state == AppState::SPINNING)
        {
            spinTimer += dt;
            float t = spinTimer / SPIN_DURATION;
            if (t >= 1.f)
            {
                t = 1.f;
                wheelRotation = wrap360(spinTargetRot);
                winnerIndex = winningIndexForRotation(wheelRotation, contestants.size());
                state = AppState::RESULT;
            }
            else
            {
                float eased = easeOutCubic(t);
                wheelRotation = spinStartRot + (spinTargetRot - spinStartRot) * eased;
            }
        }

        if (state == AppState::RESULT)
        {
            if (!confettiSpawned)
            {
                spawnConfetti(particles, sf::Vector2f(WHEEL_CENTER.x, WHEEL_CENTER.y - WHEEL_RADIUS - 20.f));
                confettiSpawned = true;
            }
            resultTimer += dt;
        }

        // ---- Draw ----
        window.clear(Palette::bgBottom);
        window.setView(window.getDefaultView());
        drawBackgroundImage(window, background);
        drawLogos(window, logos);
        drawCorner(window, topPhoto,  false, true);  // bottom left
        drawCorner(window, leftPhoto, true,  false); // top right
        drawCorner(window, starPhoto, true,  true);  // bottom right
        window.setView(appView);

        // ---- Wheel pop-up and heartbeat ----
        const bool spinning = (state == AppState::SPINNING);
        const float step = std::min(dt, 1.f / 30.f); // stay stable after a lag spike
        popVelocity += ((spinning ? SPIN_POP : 1.f) - popScale) * 140.f * step;
        popVelocity *= std::exp(-11.f * step);
        popScale += popVelocity * step;

        // beat whenever the arrow moves onto another contestant
        beat *= std::exp(-BEAT_FADE * step);
        beatCooldown -= step;
        if (spinning && !contestants.empty())
        {
            const int pointed = (int)winningIndexForRotation(wheelRotation, contestants.size());
            if (lastPointed >= 0 && pointed != lastPointed && beatCooldown <= 0.f)
            {
                beat = 1.f;
                beatCooldown = BEAT_GAP;
            }
            lastPointed = pointed;
        }
        else
        {
            lastPointed = -1;
        }
        const float wheelScale = popScale + BEAT_SIZE * beat;

        // a zoomed view centred on the wheel, so only the wheel parts grow
        sf::View wheelView = appView;
        wheelView.setCenter(WHEEL_CENTER + (appView.getCenter() - WHEEL_CENTER) / wheelScale);
        wheelView.setSize(appView.getSize() / wheelScale);
        window.setView(wheelView);

        float pulse = (std::sin(clockTime * 3.5f) + 1.f) / 2.f;
        drawGlowRings(window, pulse);

        int highlight = (state == AppState::RESULT) ? winnerIndex : -1;
        drawWheel(window, contestants, wheelRotation, fontBold, fontRegular, highlight, pulse);
        drawPointer(window);
        window.setView(appView); // everything else stays normal size

        updateAndDrawConfetti(window, particles, dt);

        // ---- Side panel ----
        sf::ConvexShape panelShadow = makeRoundedRect(sf::Vector2f(PANEL_X + 4.f, PANEL_Y + 6.f),
                                                        sf::Vector2f(PANEL_W, PANEL_H), 16.f);
        panelShadow.setFillColor(sf::Color(0, 0, 0, 70));
        window.draw(panelShadow);

        sf::ConvexShape panelBg = makeRoundedRect(sf::Vector2f(PANEL_X, PANEL_Y), sf::Vector2f(PANEL_W, PANEL_H), 16.f);
        panelBg.setFillColor(Palette::panel);
        panelBg.setOutlineThickness(1.5f);
        panelBg.setOutlineColor(Palette::panelBorder);
        window.draw(panelBg);

        // Big spin button - label reflects current state, disabled while spinning or empty
        {
            bool disabled = (state == AppState::SPINNING) || contestants.empty();
            std::string label = (state == AppState::SPINNING) ? "SPINNING..." : "SPIN THE WHEEL";
            bool hovered = ui.spinBtn.contains(mousePos);
            drawButton(window, fontBold, ui.spinBtn, label, sf::Color::White, hovered, disabled, true, 17);
        }

        // Add-contestant button OR the inline text box + confirm/cancel
        if (ui.addModeActive)
        {
            sf::ConvexShape box = makeRoundedRect(ui.inputBox.position, ui.inputBox.size, 8.f);
            box.setFillColor(sf::Color(40, 40, 50));
            box.setOutlineThickness(1.5f);
            box.setOutlineColor(sf::Color::White);
            window.draw(box);

            std::string shown = inputBuffer.empty() ? "Type a name..." : (inputBuffer + "_");
            sf::Text t(fontRegular, shown, 14);
            t.setFillColor(inputBuffer.empty() ? sf::Color(165, 165, 180) : Palette::textMain);
            sf::FloatRect b = t.getLocalBounds();
            t.setOrigin(sf::Vector2f(b.position.x, b.position.y + b.size.y / 2.f));
            t.setPosition(sf::Vector2f(ui.inputBox.position.x + 10.f, ui.inputBox.position.y + ui.inputBox.size.y / 2.f));
            window.draw(t);

            drawIconButton(window, fontBold, ui.confirmBtn, "OK", sf::Color::White, ui.confirmBtn.contains(mousePos));
            drawIconButton(window, fontBold, ui.cancelBtn, "x", sf::Color::White, ui.cancelBtn.contains(mousePos));
        }
        else
        {
            drawButton(window, fontBold, ui.addBtn, "+ Add Contestant", sf::Color::White,
                       ui.addBtn.contains(mousePos), false, true, 15);
        }

        // "CONTESTANTS" header, just above the list
        {
            sf::Text header(fontBold, "CONTESTANTS", 14);
            header.setFillColor(sf::Color::White);
            header.setStyle(sf::Text::Bold);
            header.setPosition(sf::Vector2f(PANEL_X + 18.f, ui.listStartY - 22.f));
            window.draw(header);
        }

        // Contestant rows, each with a colored dot, name, and its own "x" button
        for (size_t i = 0; i < contestants.size(); ++i)
        {
            const sf::FloatRect& row = ui.rowRects[i];

            sf::CircleShape dot(5.f);
            dot.setPosition(sf::Vector2f(row.position.x, row.position.y + row.size.y / 2.f - 5.f));
            dot.setFillColor(contestants[i].color);
            window.draw(dot);

            std::ostringstream oss;
            oss << (i + 1) << ". " << contestants[i].name;
            sf::Text t(fontRegular, oss.str(), 14);
            t.setFillColor(Palette::textMain);
            sf::FloatRect tb = t.getLocalBounds();
            t.setOrigin(sf::Vector2f(tb.position.x, tb.position.y + tb.size.y / 2.f));
            t.setPosition(sf::Vector2f(row.position.x + 16.f, row.position.y + row.size.y / 2.f));
            window.draw(t);

            drawIconButton(window, fontBold, ui.deleteBtns[i], "x", sf::Color::White,
                           ui.deleteBtns[i].contains(mousePos));
        }

        if (contestants.empty())
        {
            sf::Text t(fontRegular, "No contestants yet.", 13);
            t.setFillColor(sf::Color(165, 165, 180));
            t.setPosition(sf::Vector2f(PANEL_X + 18.f, ui.listStartY));
            window.draw(t);
        }

        // Clear-all button, right after the list
        if (ui.hasClearBtn)
        {
            drawButton(window, fontBold, ui.clearBtn, "Clear All", sf::Color::White,
                       ui.clearBtn.contains(mousePos), state == AppState::SPINNING, false, 14);
        }

        // ---- Big winner pop-up (drawn last, on top of everything) ----
        if (state == AppState::RESULT && winnerIndex >= 0 && winnerIndex < (int)contestants.size())
        {
            drawWinnerPopup(window, fontBold, fontRegular, contestants[winnerIndex].name, wasRigged, resultTimer, mousePos);
        }

        window.setView(window.getDefaultView());
        drawButton(window, fontBold, exitRect, "EXIT", Palette::danger,
                   exitRect.contains(sf::Vector2f((float)mousePixel.x, (float)mousePixel.y)),
                   false, true, exitFontSize);
        window.setView(appView);

        window.display();
    }

    return 0;
}

