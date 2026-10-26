function main()
    import("makefile_luaparser.parser", {rootdir = os.curdir()})
    local file = assert(io.open("mcu/Makefile", "rb"))
    local content = file:read("*a")
    file:close()
    local lf = content:gsub("\r\n", "\n")
    local a = parser.parse_text(lf, "mcu")
    local b = parser.parse_text(lf:gsub("\n", "\r\n"), "mcu")
    local function contains(items, text)
        for _, value in ipairs(items) do if value == text then return true end end
        return false
    end
    assert(#a.c_sources == #b.c_sources and #a.c_sources > 20)
    assert(#a.includes == 5 and #a.asm_sources == 1)
    assert(a.cc == "arm-none-eabi-gcc" and a.cxx == "arm-none-eabi-g++")
    assert(path.filename(a.linker_script) == "stm32l432kcux_flash.ld")
    assert(contains(a.defines, "STM32L432xx"))
    assert(contains(a.cpu_flags, "-mfloat-abi=hard"))
    assert(contains(a.cpu_flags, "-mfpu=fpv4-sp-d16"))
    assert(contains(a.cflags, "-ffunction-sections"))
    for _, flag in ipairs(a.cflags) do assert(not flag:match("^%-[IDOgM]"), "xmake-owned flag leaked: " .. flag) end
    for i, value in ipairs(a.c_sources) do assert(value == b.c_sources[i]) end
    local gcc = parser.parse_text(content, "mcu", {GCC_PATH = "C:/ARM/bin"})
    assert(gcc.cc == "C:/ARM/bin/arm-none-eabi-gcc")
    local nested = [[
PREFIX = arm-none-eabi-
CC = $(PREFIX)gcc
MCU = -mcpu=cortex-m4 -mthumb
LDSCRIPT = app.ld
DEBUG = 0
ifeq ($(DEBUG), 1)
C_DEFS = -DWRONG
else
ifdef MISSING
C_DEFS = -DWRONG
else
C_DEFS = -DRELEASE
endif
endif
C_SOURCES = main.c
C_SOURCES += bus.c
C_INCLUDES = -I"Core/Inc With Space"
all: ignored
C_SOURCES += ignored.c
]]
    local n = parser.parse_text(nested, "mcu")
    assert(#n.c_sources == 2 and n.defines[1] == "RELEASE")
    assert(path.filename(n.includes[1]) == "Inc With Space")
    local cyclic = nested:gsub("MCU = [^\n]+", "MCU = $(A)\nA = $(B)\nB = $(A)")
    local rejected = false
    try { function() parser.parse_text(cyclic, "mcu") end, catch { function() rejected = true end } }
    assert(rejected, "Cyclic variable must fail")
    print("Makefile parser tests passed: manifest, CRLF/LF, toolchain, nested branches, +=, quotes, cycles")
end