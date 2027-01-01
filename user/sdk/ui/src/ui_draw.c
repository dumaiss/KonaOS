/** Native coordinates are clipped before converting edges to dimensions. */
#include "kos/ui.h"
#include "kos/gfx.h"

/** Preserve all content colours between white and the sprite outline. */
static const struct gfx_rgb greys[] = {
    {0, 0, 0}, {73, 73, 73}, {182, 182, 182}, {255, 255, 255}
};

int ui_palette(void)
{
    int rc = gfx_set_palette(0, 4, greys);
    return rc < 0 ? rc : gfx_set_palette(UI_OUTLINE, 1, greys);
}

int ui_intersect(struct ui_rect *out, const struct ui_rect *a,
                 const struct ui_rect *b)
{
    if (!out || !a || !b) return -KOS_EINVAL;
    out->left = a->left > b->left ? a->left : b->left;
    out->top = a->top > b->top ? a->top : b->top;
    out->right = a->right < b->right ? a->right : b->right;
    out->bottom = a->bottom < b->bottom ? a->bottom : b->bottom;
    return out->left < out->right && out->top < out->bottom;
}

int ui_fill(const struct ui_rect *bounds, const struct ui_rect *clip,
            uint8_t shade)
{
    static const struct ui_rect screen = {0, 0, UI_WIDTH, UI_HEIGHT};
    struct ui_rect r;

    if (!bounds || !clip || shade > UI_WHITE ||
        ((bounds->left | bounds->right | clip->left | clip->right) & 1))
        return -KOS_EINVAL;
    if (!ui_intersect(&r, bounds, clip) || !ui_intersect(&r, &r, &screen))
        return 0;
    return gfx_fill_rect(r.left, r.top, r.right - r.left, r.bottom - r.top,
                         shade, GFX_OP_COPY);
}
