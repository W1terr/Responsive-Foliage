-- include subprojects
includes("lib/commonlibsse-ng")

-- set project constants
set_project("ResponsiveFoliage")
set_version("1.0.2")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")

-- add common rules
add_rules("mode.debug", "mode.releasedbg")

add_requires("nlohmann_json")

-- define targets
target("ResponsiveFoliage")
    set_version("1.0.2")
    add_rules("commonlibsse-ng.plugin", {
        name = "ResponsiveFoliage",
        author = "W1ter",
        description = "Bushes, young trees and small plants bend away when you and NPCs walk through them"
    })

    add_packages("nlohmann_json")
    add_syslinks("d3d11")

    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")

    -- third party: SKSE Menu Framework API (header only)
    add_headerfiles("lib/SKSEMenuFramework/*.h")
    add_includedirs("lib/SKSEMenuFramework")
