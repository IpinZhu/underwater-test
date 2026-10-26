-- Read the declarative header of a CubeMX Makefile. No recipes or shell commands are executed.
local function trim(s)
    return (s:gsub("^%s+", ""):gsub("%s+$", ""))
end

local function words(s)
    local result, token, quote = {}, "", nil
    for i = 1, #s do
        local c = s:sub(i, i)
        if quote then
            if c == quote then quote = nil else token = token .. c end
        elseif c == '"' or c == "'" then
            quote = c
        elseif c:match("%s") then
            if #token > 0 then table.insert(result, token); token = "" end
        else
            token = token .. c
        end
    end
    assert(not quote, "Unclosed quote in Makefile value: " .. s)
    if #token > 0 then table.insert(result, token) end
    return result
end

function parse_text(content, root, overrides)
    local vars, fixed = {}, overrides or {}
    for key, value in pairs(fixed) do vars[key] = value end
    local function expand(value, stack)
        stack = stack or {}
        return (value:gsub("%$%(([%w_%-]+)%)", function(key)
            assert(not stack[key], "Cyclic Makefile variable: " .. key)
            stack[key] = true
            local out = expand(vars[key] or "", stack)
            stack[key] = nil
            return out
        end))
    end
    content = content:gsub("\r\n", "\n"):gsub("\\\n", " ")
    local active, conditions = true, {}
    for raw in (content .. "\n"):gmatch("([^\n]*)\n") do
        local line = trim((raw:gsub("#.*$", "")))
        if line:match("^all%s*:") then break end
        local kind, expr = line:match("^(ifn?def)%s+(.+)$")
        if not kind then kind, expr = line:match("^(ifeq)%s*(%b())$") end
        if kind then
            local yes
            if kind == "ifeq" then
                local a, b = expr:match("^%((.-),(.-)%)$")
                assert(a and b, "Unsupported Makefile condition: " .. line)
                yes = trim(expand(a)) == trim(expand(b))
            else
                yes = trim(expand(vars[trim(expr)] or "")) ~= ""
                if kind == "ifndef" then yes = not yes end
            end
            table.insert(conditions, {parent = active, branch = yes})
            active = active and yes
        elseif line == "else" then
            local condition = conditions[#conditions]
            assert(condition and not condition.alternate, "Unexpected Makefile else")
            condition.alternate = true
            active = condition.parent and not condition.branch
        elseif line == "endif" then
            local condition = table.remove(conditions)
            assert(condition, "Unexpected Makefile endif")
            active = condition.parent
        elseif active then
            local key, operator, value = line:match("^([%w_%-]+)%s*([:+?]?=)%s*(.*)$")
            if key and fixed[key] == nil then
                if operator == "+=" then vars[key] = (vars[key] or "") .. " " .. value
                elseif operator == ":=" then vars[key] = expand(value)
                elseif operator ~= "?=" or vars[key] == nil then vars[key] = value end
            end
        end
    end
    assert(#conditions == 0, "Unclosed Makefile conditional")
    local function value(key) return trim(expand(vars[key] or "")) end
    local function paths(key, prefix)
        local result = {}
        for _, token in ipairs(words(value(key))) do
            if prefix then
                assert(token:sub(1, #prefix) == prefix, "Expected " .. prefix .. " in " .. key)
                token = token:sub(#prefix + 1)
            end
            table.insert(result, path.join(root, token))
        end
        return result
    end
    local cflags = {}
    for _, flag in ipairs(words(value("CFLAGS"))) do
        -- xmake owns dependency files, include/define arguments and debug/release optimization.
        if not flag:match("^%-[IDOg]") and not flag:match("^%-M") then table.insert(cflags, flag) end
    end
    local defines, libraries = {}, {}
    for _, flag in ipairs(words(value("C_DEFS"))) do
        assert(flag:sub(1, 2) == "-D", "Invalid C_DEFS flag: " .. flag)
        table.insert(defines, flag:sub(3))
    end
    for _, flag in ipairs(words(value("LIBS"))) do
        assert(flag:sub(1, 2) == "-l", "Invalid LIBS flag: " .. flag)
        table.insert(libraries, flag:sub(3))
    end
    local cc = value("CC")
    assert(cc:match("gcc$"), "CubeMX Makefile must select an ARM GCC toolchain")
    local script = value("LDSCRIPT")
    assert(script ~= "", "Makefile is missing LDSCRIPT")
    return {
        cc = cc, cxx = cc:gsub("gcc$", "g++"), ar = cc:gsub("gcc$", "ar"),
        objcopy = value("CP"), size = value("SZ"), target = value("TARGET"),
        c_sources = paths("C_SOURCES"), asm_sources = paths("ASM_SOURCES"),
        asm_cpp_sources = paths("ASMM_SOURCES"), includes = paths("C_INCLUDES", "-I"),
        asm_includes = paths("AS_INCLUDES", "-I"), library_dirs = paths("LIBDIR", "-L"),
        defines = defines, libraries = libraries, cpu_flags = words(value("MCU")),
        cflags = cflags, linker_script = path.join(root, script)
    }
end

function parse(filename, overrides)
    local file = assert(io.open(filename, "rb"), "CubeMX Makefile not found: " .. filename)
    local content = file:read("*a")
    file:close()
    return parse_text(content, path.directory(filename), overrides)
end