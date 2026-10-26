set_project("underwater-recorder")
set_version("0.1.0")
set_languages("c11", "cxx20")
set_defaultplat("cross")
set_defaultarchs("arm")
add_rules("mode.debug", "mode.release")
option("host_tests")
    set_default(false)
    set_showmenu(true)
option_end()
option("hardware_test")
    set_default(false)
    set_showmenu(true)
option_end()
option("autostart")
    set_default(false)
    set_showmenu(true)
option_end()
option("mcu_root")
    set_default("mcu/l432")
    set_showmenu(true)
option_end()
option("arm_llvm")
    set_default(false)
    set_showmenu(true)
option_end()
option("arm_gcc_root")
    set_default("C:/ENV/EmbeddedToolchain")
    set_showmenu(true)
option_end()
local function headers()
    for _, dir in ipairs(os.dirs("components/*/include")) do add_includedirs(dir) end
end
if has_config("host_tests") then
    target("tests")
        set_kind("binary")
        add_files("components/*/src/*.cpp", "tests/host/*.cpp")
        headers()
        add_includedirs("tests/host")
        add_cxxflags("-Wall", "-Wextra", "-Werror", {force = true})
        add_tests("components")
    target_end()
else
    toolchain("underwater-arm")
        set_kind("standalone")
        if has_config("arm_llvm") then
            set_toolset("cc", "clang")
            set_toolset("cxx", "clang++")
            set_toolset("as", "clang")
            set_toolset("ld", "clang++")
        else
            set_toolset("cc", "arm-none-eabi-gcc")
            set_toolset("cxx", "arm-none-eabi-g++")
            set_toolset("as", "arm-none-eabi-gcc")
            set_toolset("ld", "arm-none-eabi-g++")
        end
        set_toolset("ar", "arm-none-eabi-ar")
    toolchain_end()
    target("underwater")
        set_kind("binary")
        set_filename("underwater.elf")
        set_toolchains("underwater-arm")
        local root = get_config("mcu_root") or "mcu/l432"
        local hal = root .. "/Drivers/STM32L4xx_HAL_Driver"
        local cmsis = root .. "/Drivers/CMSIS"
        add_files("components/*/src/*.cpp", "app/src/*.cpp", "platform/stm32/src/*.cpp", "platform/stm32/src/*.c")
        -- main.c is included exactly once through cubemx_bridge.c, with its main renamed.
        add_files(root .. "/Core/Src/system_stm32l4xx.c", root .. "/Core/Src/stm32l4xx_it.c",
                  root .. "/Core/Src/stm32l4xx_hal_msp.c")
        add_files(cmsis .. "/Device/ST/STM32L4xx/Source/Templates/gcc/startup_stm32l432xx.s")
        local modules = {"", "_adc", "_adc_ex", "_cortex", "_dma", "_dma_ex", "_exti", "_flash",
            "_flash_ex", "_flash_ramfunc", "_gpio", "_i2c", "_i2c_ex", "_pwr", "_pwr_ex",
            "_rcc", "_rcc_ex", "_rtc", "_rtc_ex", "_spi", "_spi_ex", "_uart", "_uart_ex"}
        for _, module in ipairs(modules) do add_files(hal .. "/Src/stm32l4xx_hal" .. module .. ".c") end
        headers()
        add_includedirs("app/inc", "platform/stm32/include", root .. "/Core/Inc", hal .. "/Inc",
            hal .. "/Inc/Legacy", cmsis .. "/Include", cmsis .. "/Device/ST/STM32L4xx/Include")
        add_defines("USE_HAL_DRIVER", "STM32L432xx")
        add_defines('UW_CUBEMX_MAIN="' .. path.absolute(root .. "/Core/Src/main.c"):gsub("\\", "/") .. '"')
        if has_config("hardware_test") then add_defines("UW_HARDWARE_TEST=1") end
        if has_config("autostart") then add_defines("UW_AUTOSTART=1") end
        local cpu = {"-mcpu=cortex-m4", "-mthumb", "-mfpu=fpv4-sp-d16", "-mfloat-abi=hard"}
        add_cxflags(cpu, "-ffunction-sections", "-fdata-sections", "-Wall", "-Wextra", {force = true})
        add_asflags(cpu, "-x", "assembler-with-cpp", {force = true})
        add_cxxflags("-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics", {force = true})
        if not has_config("arm_llvm") then
        add_ldflags(cpu, "-T" .. path.absolute("platform/stm32/stm32l432kc.ld"),
            "-Wl,--gc-sections", "-Wl,-Map=" .. path.absolute("build/underwater.map"),
            "-nostartfiles", "--specs=nano.specs", "--specs=nosys.specs", {force = true})
        add_syslinks("m", "c")
        end
        if has_config("arm_llvm") then
            local gcc = get_config("arm_gcc_root") or "C:/ENV/EmbeddedToolchain"
            local versions = os.dirs(gcc .. "/lib/gcc/arm-none-eabi/*")
            -- Compiler diagnostics report missing libraries if the configured root is invalid.
            table.sort(versions)
            local libgcc = versions[#versions]
            local version = path.filename(libgcc)
            add_cxflags("--target=arm-none-eabi", "--sysroot=" .. gcc .. "/arm-none-eabi", {force = true})
            add_asflags("--target=arm-none-eabi", {force = true})
            add_includedirs(gcc .. "/arm-none-eabi/include/c++/" .. version,
                gcc .. "/arm-none-eabi/include/c++/" .. version .. "/arm-none-eabi/thumb/v7e-m+fp/hard",
                gcc .. "/arm-none-eabi/include/c++/" .. version .. "/arm-none-eabi")
            add_ldflags(cpu, "--target=arm-none-eabi", "-fuse-ld=lld", "-nostdlib",
                "-T" .. path.absolute("platform/stm32/stm32l432kc.ld"), "-Wl,--gc-sections",
                "-Wl,-Map=" .. path.absolute("build/underwater.map"),
                "-L" .. gcc .. "/arm-none-eabi/lib/thumb/v7e-m+fp/hard",
                "-L" .. libgcc .. "/thumb/v7e-m+fp/hard", "-Wl,--start-group",
                "-lc_nano", "-lm", "-lgcc", "-lnosys", "-Wl,--end-group", {force = true})
        end
        after_build(function(target)
            import("lib.detect.find_program")
            local objcopy = find_program("llvm-objcopy") or find_program("arm-none-eabi-objcopy")
            assert(objcopy, "objcopy not found")
            local stem = target:targetfile():gsub("%.elf$", "")
            os.vrunv(objcopy, {"-O", "ihex", target:targetfile(), stem .. ".hex"})
            os.vrunv(objcopy, {"-O", "binary", target:targetfile(), stem .. ".bin"})
        end)
        on_run(function(target)
            import("core.base.option")
            import("lib.detect.find_program")
            local args = option.get("arguments") or {}
            local preview = #args == 1 and args[1] == "preview"
            assert(#args == 0 or preview, "Usage: xmake run [underwater] [preview]")
            local image = path.absolute(target:targetfile()):gsub("\\", "/")
            local cfg = path.absolute("openocd-underwater.cfg")
            local command = "program {" .. image .. "} verify reset exit"
            if preview then
                print("Preview only; no programmer or board is accessed.")
                print("openocd -f %s -c %s", cfg, command)
                return
            end
            local openocd = find_program("openocd")
            assert(openocd, "OpenOCD not found; add its bin directory to PATH")
            os.vrunv(openocd, {"-f", cfg, "-c", command})
        end)
    target_end()
end