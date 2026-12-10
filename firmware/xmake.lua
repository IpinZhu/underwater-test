set_project("underwater-recorder")
set_version("0.1.0")
set_languages("c11", "cxx20")
set_defaultplat("cross")
set_defaultarchs("arm")
add_rules("mode.debug", "mode.release")

for _, name in ipairs({"host_tests", "hardware_test", "autostart"}) do
    option(name)
        set_default(false)
        set_showmenu(true)
    option_end()
end

local function component_headers()
    for _, dir in ipairs(os.dirs("components/*/include")) do add_includedirs(dir) end
end

if has_config("host_tests") then
    target("tests")
        set_kind("binary")
        add_files("components/*/src/*.cpp|bmi088/src/*.cpp", "tests/host/*.cpp")
        component_headers()
        add_includedirs("tests/host")
        add_cxxflags("-Wall", "-Wextra", "-Werror", {force = true})
        add_tests("components")
    target_end()
else
    toolchain("cubemx-gcc")
        set_kind("standalone")
        on_load(function(tc)
            import("makefile_luaparser.parser")
            local mcu = parser.parse("mcu/Makefile")
            tc:set("toolset", "cc", mcu.cc)
            tc:set("toolset", "cxx", mcu.cxx)
            tc:set("toolset", "as", mcu.cc)
            tc:set("toolset", "ld", mcu.cxx)
            tc:set("toolset", "ar", mcu.ar)
        end)
    toolchain_end()

    target("underwater")
        set_kind("binary")
        set_filename("underwater.elf")
        set_toolchains("cubemx-gcc")
        add_files("app/src/*.cpp", "components/*/src/*.cpp|bmi088/src/*.cpp", "platform/stm32/src/*.cpp", "platform/stm32/src/*.c")
        add_includedirs("app/inc", "platform/stm32/include")
        component_headers()
        add_cxxflags("-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics", {force = true})
        if has_config("hardware_test") then add_defines("UW_HARDWARE_TEST=1") end
        if has_config("autostart") then add_defines("UW_AUTOSTART=1") end
        on_load(function(target)
            import("makefile_luaparser.parser")
            local mcu = parser.parse("mcu/Makefile")
            local entry
            for _, source in ipairs(mcu.c_sources) do
                if path.filename(source) == "main.c" then entry = source
                else target:add("files", source) end
            end
            assert(entry, "mcu/Makefile must list generated main.c")
            -- Bridge includes the generated main once to reuse its static MX_* initializers.
            target:add("defines", 'UW_CUBEMX_MAIN="' .. path.absolute(entry):gsub("\\", "/") .. '"')
            target:add("files", mcu.asm_sources)
            target:add("files", mcu.asm_cpp_sources)
            target:add("includedirs", mcu.includes)
            target:add("includedirs", mcu.asm_includes)
            target:add("defines", mcu.defines)
            target:add("cxflags", mcu.cflags, {force = true})
            target:add("asflags", mcu.cpu_flags, {force = true})
            target:add("asflags", {"-x", "assembler-with-cpp"}, {force = true})
            target:add("ldflags", mcu.cpu_flags, {force = true})
            target:add("ldflags", {"-specs=nano.specs", "-Wl,-T," .. path.absolute(mcu.linker_script) .. ",--defsym=_Min_Stack_Size=4096",
                "-Wl,--gc-sections",
                "-Wl,-Map=" .. path.absolute(path.join(target:targetdir(), "underwater.map"))}, {force = true})
            target:add("linkdirs", mcu.library_dirs)
            target:add("syslinks", mcu.libraries)
            target:data_set("cubemx", mcu)
        end)
        after_build(function(target)
            local mcu = target:data("cubemx")
            local stem = target:targetfile():gsub("%.elf$", "")
            os.vrunv(mcu.objcopy, {"-O", "ihex", target:targetfile(), stem .. ".hex"})
            os.vrunv(mcu.objcopy, {"-O", "binary", target:targetfile(), stem .. ".bin"})
            os.vrunv(mcu.size, {target:targetfile()})
        end)
        on_run(function(target)
            import("core.base.option")
            import("lib.detect.find_program")
            local args = option.get("arguments") or {}
            local preview = #args == 1 and args[1] == "preview"
            assert(#args == 0 or preview, "Usage: xmake run [underwater] [preview]")
            local image = path.absolute(target:targetfile()):gsub("\\", "/")
            local cfg = path.absolute("openocd.cfg")
            local command = "program {" .. image .. "} verify reset exit"
            if preview then
                print("Preview only; no hardware accessed.")
                print("openocd -f %s -c %s", cfg, command)
                return
            end
            local openocd = find_program("openocd")
            assert(openocd, "OpenOCD not found in PATH")
            os.vrunv(openocd, {"-f", cfg, "-c", command})
        end)
    target_end()
end