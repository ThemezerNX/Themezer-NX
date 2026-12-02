#include "gfx/texture.hpp"

#include "gfx/renderer.hpp"
#include "libs/thumbhash.h"
#include "sys/log.hpp"

#include "gfx/text.hpp"

#include <SDL2/SDL_image.h>
#include <mbedtls/base64.h>
#ifndef TZ_DESKTOP
#include <malloc.h>
#include <webp/decode.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace tz::gfx
{

namespace
{
constexpr int kCornerSegments = 10;

#ifndef TZ_DESKTOP
// SDL's GLES2 renderer checks GL errors only in a debug context: a texture the GPU had no room for came back as a
// blank one, and its card showed neither its picture nor its placeholder.
unsigned glError()
{
    using GetError = unsigned (*)();
    static const auto getError = reinterpret_cast<GetError>(SDL_GL_GetProcAddress("glGetError"));
    unsigned first = 0;
    for (unsigned error; getError && (error = getError()) != 0;) // GL keeps one flag per kind of error
        first = first ? first : error;
    return first;
}
#endif

// Textures of pictures let go of, kept to be filled again by the next picture of their size. The GPU's buffers come
// from the heap (mesa's nouveau_bo_new: memalign), so a texture made and freed for every card scrolled past left the
// heap in pieces, and after a while a 426x240 one (GL error 0x505) or a full-screen one found no piece big enough with
// most of it free. Kept, a card's preview (always 426x240, the SD card's too) and the full screen's reuse theirs.
// Only textures of a few fixed sizes are kept: kept textures of every size (text lines, placeholders) left the heap in
// more pieces, not fewer (run 14: the largest block down to 64 KB).
constexpr size_t kSpares = 24;    // up to 640x360: the cards'
constexpr size_t kBigSpares = 1;  // larger: the full screen's
constexpr int kBigPixels = 640 * 360;
std::vector<SDL_Texture*> spares;
// The full screen's own, made at the start while the heap is whole and never let go: its texture (in spares while no
// picture shows it) and the pixels a full-screen picture is decoded into. Each needed a new piece of the heap, 7.4 MB
// for the texture (the GPU's buffer and mesa's copy) and 3.6 MB for the pixels, and after a while of scrolling the
// largest piece left was under 1 MB with 69 MB free.
constexpr int kFullWidth = 1280, kFullHeight = 720;
SDL_Texture* fullTexture = nullptr;
void* fullPixels = nullptr;
std::atomic<bool> fullPixelsTaken{false};
size_t liveTextures = 0;
size_t liveBytes = 0;
size_t failures = 0;

SDL_Texture* reuse(SDL_Surface* surface)
{
    for (auto it = spares.begin(); it != spares.end(); ++it)
    {
        Uint32 format = 0;
        int w = 0, h = 0;
        if (SDL_QueryTexture(*it, &format, nullptr, &w, &h) != 0 || w != surface->w || h != surface->h ||
            format != surface->format->format)
            continue;
        SDL_Texture* texture = *it;
        spares.erase(it);
        // SDL doesn't check GL's errors: a fill that failed would leave a blank picture
        if (SDL_UpdateTexture(texture, nullptr, surface->pixels, surface->pitch) == 0
#ifndef TZ_DESKTOP
            && glError() == 0
#endif
        )
            return texture;
        if (texture == fullTexture)
            spares.push_back(texture); // the reserved one stays, for good: the next fill overwrites what this left
        else
            SDL_DestroyTexture(texture);
        return nullptr;
    }
    return nullptr;
}

void failed(const char* why, int width, int height, unsigned error)
{
    ++failures;
#ifndef TZ_DESKTOP
    const struct mallinfo heap = mallinfo();
    log::warn("Texture %dx%d: %s 0x%x; %zu pictures (%zu KB) and %zu text lines live, %zu spare; heap %zu KB free of "
              "%zu KB",
              width, height, why, error, liveTextures, liveBytes / 1024, textLineCount(), spares.size(),
              static_cast<size_t>(heap.fordblks) / 1024, static_cast<size_t>(heap.arena) / 1024);
#else
    log::warn("Texture %dx%d: %s 0x%x (%s)", width, height, why, error, SDL_GetError());
#endif
}
} // namespace

Picture::Picture(SDL_Texture* texture, int width, int height) : texture_(texture), width_(width), height_(height)
{
    ++liveTextures;
    liveBytes += static_cast<size_t>(width) * height * 4;
}

Picture::~Picture()
{
    --liveTextures;
    liveBytes -= static_cast<size_t>(width_) * height_ * 4;
    if (!texture_)
        return;
    // the full screen's reserved texture always goes back: destroyed, the reservation would be lost
    if (texture_ == fullTexture)
    {
        spares.push_back(texture_);
        return;
    }
    const bool big = width_ * height_ > kBigPixels;
    // big spares besides the reserved one, which doesn't take another's place
    const size_t kept = static_cast<size_t>(std::count_if(spares.begin(), spares.end(), [](SDL_Texture* spare) {
        int w = 0, h = 0;
        SDL_QueryTexture(spare, nullptr, nullptr, &w, &h);
        return spare != fullTexture && w * h > kBigPixels;
    }));
    const bool tiny = width_ * height_ < 128 * 128; // a placeholder's: cheap to make again, and of all sizes
    if (!tiny && (big ? kept < kBigSpares : spares.size() - kept < kSpares))
        spares.push_back(texture_);
    else
        SDL_DestroyTexture(texture_);
}

std::shared_ptr<Picture> Picture::fromSurface(SDL_Surface* surface)
{
    if (!surface)
        return nullptr;
    std::unique_ptr<SDL_Surface, void (*)(SDL_Surface*)> owned(surface, freeSurface);
    const int width = surface->w;
    const int height = surface->h;
#ifndef TZ_DESKTOP
    if (const unsigned earlier = glError())
        log::warn("GL error 0x%x before making a %dx%d texture", earlier, width, height);
#endif
    unsigned error = 0;
    // a new texture, or nullptr with error set: SDL doesn't check GL's errors, so a texture it returns may be blank
    const auto make = [&]() -> SDL_Texture* {
        SDL_Texture* made = SDL_CreateTextureFromSurface(sdl(), surface);
#ifndef TZ_DESKTOP
        if ((error = made ? glError() : 0) != 0)
        {
            SDL_DestroyTexture(made);
            return nullptr;
        }
#endif
        return made;
    };
    SDL_Texture* texture = width > 0 && height > 0 ? reuse(surface) : nullptr;
    if (!texture && width > 0 && height > 0 && !(texture = make()) && !spares.empty())
    {
        // none of its size to fill, and no room for a new one: the spares give their room back for one more try, all
        // but the full screen's, which is there so it never has to
        std::erase_if(spares, [](SDL_Texture* spare) {
            if (spare == fullTexture)
                return false;
            SDL_DestroyTexture(spare);
            return true;
        });
        texture = make();
    }
    owned.reset();
    if (!texture)
    {
        failed(error ? "GL error" : "not made", width, height, error);
        return nullptr;
    }
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    Picture* picture = nullptr;
    try
    {
        picture = new Picture(texture, width, height);
    }
    catch (const std::bad_alloc&)
    {
        // the full screen's was taken out of the spares by reuse: it goes back, or the reservation is lost for good
        if (texture == fullTexture)
            spares.push_back(texture);
        else
            SDL_DestroyTexture(texture);
        throw;
    }
    return std::shared_ptr<Picture>(picture); // if this throws, it deletes the picture, which gives the texture back
}

void reserveFullScreen()
{
    // all the spares there can be, so ~Picture's push_back (noexcept) never allocates: kSpares counts the full screen's
    spares.reserve(kSpares + kBigSpares + 1);
    const size_t bytes = size_t{kFullWidth} * kFullHeight * 4;
    fullPixels = std::malloc(bytes);
    fullTexture = SDL_CreateTexture(sdl(), SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, kFullWidth, kFullHeight);
    // filled once now, so what mesa keeps for an upload is made now too; without its pixels to fill it, or with a fill
    // that failed, it isn't kept
    bool filled = false;
    if (fullTexture && fullPixels)
    {
        std::memset(fullPixels, 0, bytes);
        filled = SDL_UpdateTexture(fullTexture, nullptr, fullPixels, kFullWidth * 4) == 0;
#ifndef TZ_DESKTOP
        if (const unsigned error = glError())
        {
            log::warn("Full screen: filling its texture gave GL error 0x%x", error);
            filled = false;
        }
#endif
    }
    if (filled)
    {
        SDL_SetTextureBlendMode(fullTexture, SDL_BLENDMODE_BLEND);
        spares.push_back(fullTexture);
    }
    else if (fullTexture)
    {
        SDL_DestroyTexture(fullTexture);
        fullTexture = nullptr;
    }
    log::info("Full screen: a %dx%d texture %s, its pixels %s", kFullWidth, kFullHeight,
              fullTexture ? "kept" : "not made", fullPixels ? "kept" : "not made");
}

void freeSurface(SDL_Surface* surface)
{
    const bool full = surface && fullPixels && surface->pixels == fullPixels;
    SDL_FreeSurface(surface);
    if (full)
        fullPixelsTaken = false;
}

void logTextureCost()
{
#ifndef TZ_DESKTOP
    // what a texture costs the heap, its GPU buffer included: the start of a log says whether the GPU's memory is the
    // heap's (it is with this mesa) and how much a card's preview really takes
    const auto cost = [](int w, int h) -> long {
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
        if (!surface)
            return -1;
        const long before = mallinfo().uordblks;
        SDL_Texture* texture = SDL_CreateTextureFromSurface(sdl(), surface);
        const long after = mallinfo().uordblks;
        SDL_DestroyTexture(texture);
        SDL_FreeSurface(surface);
        return texture ? after - before : -1;
    };
    log::info("Textures from the heap: 426x240 %ld KB, 32x18 %ld KB, 1280x720 %ld KB", cost(426, 240) / 1024,
              cost(32, 18) / 1024, cost(1280, 720) / 1024);
#endif
}

TextureStats textureStats()
{
    return {liveTextures, liveBytes, spares.size(), failures};
}

void releaseSpareTextures()
{
    for (SDL_Texture* spare : std::exchange(spares, {}))
        SDL_DestroyTexture(spare);
    fullTexture = nullptr;
}

std::shared_ptr<Picture> Picture::load(const char* path)
{
    return fromSurface(IMG_Load(path));
}

void Picture::draw(float x, float y, float w, float h, float alpha) const
{
    const SDL_FRect dst{x + offsetX(), y + offsetY(), w, h};
    SDL_SetTextureColorMod(texture_, 255, 255, 255);
    SDL_SetTextureAlphaMod(texture_, static_cast<Uint8>(255 * std::clamp(alpha * opacity(), 0.0f, 1.0f)));
    SDL_RenderCopyF(sdl(), texture_, nullptr, &dst);
}

void Picture::drawContain(float x, float y, float w, float h, float alpha) const
{
    const float scale = std::min(w / width_, h / height_);
    const float dw = width_ * scale;
    const float dh = height_ * scale;
    draw(std::round(x + (w - dw) / 2), std::round(y + (h - dh) / 2), std::round(dw), std::round(dh), alpha);
}

void Picture::drawCover(float x, float y, float w, float h, float radius, float alpha) const
{
    const float boxAspect = w / h;
    const float aspect = static_cast<float>(width_) / height_;
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    if (aspect > boxAspect)
    {
        const float shown = boxAspect / aspect;
        u0 = (1 - shown) / 2;
        u1 = u0 + shown;
    }
    else
    {
        const float shown = aspect / boxAspect;
        v0 = (1 - shown) / 2;
        v1 = v0 + shown;
    }
    x += offsetX();
    y += offsetY();
    const Uint8 a = static_cast<Uint8>(255 * std::clamp(alpha * opacity(), 0.0f, 1.0f));
    const auto vertex = [&](float px, float py) {
        return SDL_Vertex{{px, py}, {255, 255, 255, a}, {u0 + (u1 - u0) * (px - x) / w, v0 + (v1 - v0) * (py - y) / h}};
    };

    radius = std::min({radius, w / 2, h / 2});
    std::vector<SDL_Vertex> outline;
    if (radius <= 0.5f)
    {
        outline = {vertex(x, y), vertex(x + w, y), vertex(x + w, y + h), vertex(x, y + h)};
    }
    else
    {
        const float cx[4] = {x + w - radius, x + w - radius, x + radius, x + radius};
        const float cy[4] = {y + radius, y + h - radius, y + h - radius, y + radius};
        for (int corner = 0; corner < 4; ++corner)
        {
            // from the top right clockwise: -90° to 0°, 0° to 90°...
            const float start = static_cast<float>(M_PI) * (-0.5f + 0.5f * corner);
            for (int i = 0; i <= kCornerSegments; ++i)
            {
                const float angle = start + static_cast<float>(M_PI) * 0.5f * i / kCornerSegments;
                outline.push_back(vertex(cx[corner] + std::cos(angle) * radius, cy[corner] + std::sin(angle) * radius));
            }
        }
    }
    std::vector<SDL_Vertex> vertices;
    vertices.reserve(outline.size() * 3);
    const SDL_Vertex middle = vertex(x + w / 2, y + h / 2);
    for (size_t i = 0; i < outline.size(); ++i)
    {
        vertices.push_back(middle);
        vertices.push_back(outline[i]);
        vertices.push_back(outline[(i + 1) % outline.size()]);
    }
    SDL_SetTextureColorMod(texture_, 255, 255, 255);
    SDL_SetTextureAlphaMod(texture_, 255);
    SDL_RenderGeometry(sdl(), texture_, vertices.data(), static_cast<int>(vertices.size()), nullptr, 0);
}

#ifndef TZ_DESKTOP
namespace
{
// A WebP straight into one surface in the pictures' format, at full size, else at half: SDL_image made a surface of
// its own and then a copy, and in album mode, its heap's free memory in pieces, a full-screen picture's 3.6 MB in one
// piece wasn't always there. Half its pixels on the screen beat none. SDL's error says why when it fails.
SDL_Surface* decodeWebp(const uint8_t* data, size_t size, int width, int height)
{
    for (int shrink = 1; shrink <= 2; shrink *= 2)
    {
        const int w = std::max(1, width / shrink), h = std::max(1, height / shrink);
        // the full screen's own pixels when they're free; a picture of another size, or a second at once, its own
        const bool full = w == kFullWidth && h == kFullHeight && fullPixels && !fullPixelsTaken.exchange(true);
        SDL_Surface* surface =
            full ? SDL_CreateRGBSurfaceWithFormatFrom(fullPixels, w, h, 32, w * 4, SDL_PIXELFORMAT_ABGR8888)
                 : SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
        if (full && !surface)
            fullPixelsTaken = false;
        if (!surface)
        {
            SDL_SetError("no memory for %dx%d, the largest block %zu KB", w, h, log::largestBlock() / 1024);
            continue;
        }
        WebPDecoderConfig config;
        WebPInitDecoderConfig(&config);
        config.options.use_scaling = shrink > 1;
        config.options.scaled_width = w;
        config.options.scaled_height = h;
        config.output.colorspace = MODE_RGBA; // R, G, B, A in memory: ABGR8888 on the Switch
        config.output.is_external_memory = 1;
        config.output.u.RGBA.rgba = static_cast<uint8_t*>(surface->pixels);
        config.output.u.RGBA.stride = surface->pitch;
        config.output.u.RGBA.size = static_cast<size_t>(surface->pitch) * h;
        const VP8StatusCode status = WebPDecode(data, size, &config);
        WebPFreeDecBuffer(&config.output);
        if (status == VP8_STATUS_OK)
        {
            if (shrink > 1)
                log::warn("Picture %dx%d decoded at half its size: no room for it whole", width, height);
            return surface;
        }
        freeSurface(surface);
        SDL_SetError("WebP decoding failed (%d)", static_cast<int>(status));
        if (status != VP8_STATUS_OUT_OF_MEMORY)
            return nullptr;
    }
    return nullptr;
}
} // namespace
#endif

SDL_Surface* decodeImage(const void* data, size_t size)
{
    if (!data || size == 0)
        return nullptr;
#ifndef TZ_DESKTOP
    WebPBitstreamFeatures features;
    if (WebPGetFeatures(static_cast<const uint8_t*>(data), size, &features) == VP8_STATUS_OK && !features.has_animation)
        return decodeWebp(static_cast<const uint8_t*>(data), size, features.width, features.height);
#endif
    SDL_RWops* rw = SDL_RWFromConstMem(data, static_cast<int>(size));
    if (!rw)
        return nullptr;
    SDL_Surface* surface = IMG_Load_RW(rw, 1);
    if (!surface || surface->format->format == SDL_PIXELFORMAT_ABGR8888)
        return surface;
    // one format for every picture, which the renderer takes as it is; not copied when it's already in it (WebP
    // with alpha): an HD picture, 3.6 MB, failed to decode with two copies of it at once
    SDL_Surface* converted = SDL_ConvertSurfaceFormat(surface, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(surface);
    return converted;
}

namespace
{

// A ThumbHash drawn, 32 on its longer side, as the website draws them.
SDL_Surface* drawThumbHash(const uint8_t* hash, size_t length)
{
    uint8_t* pixels = nullptr;
    int width = 0;
    int height = 0;
    if (!ThumbHashToRGBA(hash, length, 32, &pixels, &width, &height) || !pixels)
        return nullptr;
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_ABGR8888);
    if (surface)
    {
        for (int row = 0; row < height; ++row)
            std::memcpy(static_cast<uint8_t*>(surface->pixels) + row * surface->pitch, pixels + row * width * 4,
                        static_cast<size_t>(width) * 4);
    }
    std::free(pixels);
    return surface;
}

} // namespace

SDL_Surface* thumbHashSurface(std::string_view base64)
{
    if (base64.empty())
        return nullptr;
    std::vector<unsigned char> hash(base64.size() * 3 / 4 + 4);
    size_t length = 0;
    if (mbedtls_base64_decode(hash.data(), hash.size(), &length, reinterpret_cast<const unsigned char*>(base64.data()),
                              base64.size()) != 0)
        return nullptr;
    return drawThumbHash(hash.data(), length);
}

SDL_Surface* thumbHashOf(SDL_Surface* picture)
{
    if (!picture || picture->format->format != SDL_PIXELFORMAT_ABGR8888)
        return nullptr;
    // its pixels row after row: ABGR8888 is RGBA in memory
    const size_t row = static_cast<size_t>(picture->w) * 4;
    std::vector<uint8_t> rgba(row * static_cast<size_t>(picture->h));
    SDL_LockSurface(picture);
    for (int y = 0; y < picture->h; ++y)
        std::memcpy(rgba.data() + row * static_cast<size_t>(y), static_cast<uint8_t*>(picture->pixels) + y * picture->pitch,
                    row);
    SDL_UnlockSurface(picture);
    uint8_t hash[THUMBHASH_MAX_LENGTH];
    size_t length = 0;
    if (!RGBAToThumbHash(picture->w, picture->h, rgba.data(), hash, &length))
        return nullptr;
    return drawThumbHash(hash, length);
}

} // namespace tz::gfx
