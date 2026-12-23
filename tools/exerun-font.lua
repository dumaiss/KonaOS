-- Supply glyphs to the MAME plugin when its native image reader cannot
-- locate the current foreground terminal's font. The plugin owns the
-- console decoder, keyboard and run session.
local api = emu.plugin.konaos
local session = require("konaos/session")
if session.handle then
    return
end

local console = api.console
local native_font = console.font_from_image

console.font_from_image = function(path)
    local ok, result = pcall(native_font, path)
    if ok then
        return result
    end
    local glyph_file = assert(io.open(os.getenv("KONAOS_CONSOLE_FONT"), "rb"))
    local glyphs = glyph_file:read(2049) or ""
    glyph_file:close()
    local flash = assert(io.open(path, "rb"))
    local image = flash:read(524289) or ""
    flash:close()
    if #glyphs == 2048 and #image == 524288 and image:find(glyphs, 1, true) then
        return glyphs
    end
    error(result, 0)
end

session.start(api, os.getenv("KONAOS_SDK_SESSION"))
