//
// Created by droc101 on 11/18/25.
//

#include "MapCompileWindow.h"
#include <game_sdk/Window.h>
#include <game_sdk/WindowManager.h>
#include <game_sdk/windows/CompileProgressWindow.h>
#include <imgui.h>
#include <SDL3/SDL_filesystem.h>
#include "MapEditor.h"

void MapCompileWindow::StartCompile()
{
    if (MapEditor::mapFile.empty())
    {
        ErrorMessage("The level must be saved before compiling");
        return;
    }

    CompileProgressWindow::CompileOptions opts{};
    opts.compileProcess = SDL_GetBasePath();
    opts.compileProcess += "mapcomp";
#ifdef WIN32
    opts.compileProcess += ".exe";
#endif

    opts.compileArguments = {
        "--map-source=" + MapEditor::mapFile,
        "--assets-dir=" + Options::Get().GetAssetsPath(),
        "--executable-dir=" + Options::Get().GetExecutablePath(),
        "--no-ansi",
    };

    switch (compileMode)
    {
        case CompileMode::SKIP_LIGHTING:
            opts.compileArguments.emplace_back("--skip-lighting");
            opts.compileArguments.emplace_back("--fast-compression");
            break;
        case CompileMode::FAST:
            opts.compileArguments.emplace_back("--low-resolution");
            opts.compileArguments.emplace_back("--fast-compression");
            opts.compileArguments.emplace_back("--bounces=2");
            opts.compileArguments.emplace_back("--samples=2048");
            break;
        case CompileMode::NORMAL:
            opts.compileArguments.emplace_back("--bounces=4");
            opts.compileArguments.emplace_back("--samples=8192");
            break;
        case CompileMode::FULL:
            opts.compileArguments.emplace_back("--bounces=8");
            opts.compileArguments.emplace_back("--samples=16384");
            break;
    }

    if (verbose)
    {
        opts.compileArguments.emplace_back("--verbose");
    }

    if (playMap)
    {
        const std::string mapName = std::filesystem::path(MapEditor::mapFile).stem().string();
        opts.postCompileProcess = Options::Get().gameExecutablePath;
        opts.postCompileArguments = {
            "--map=" + mapName,
            "--game=" + Options::Get().GetAssetsPath(),
            "--nosteam",
            "--show-console",
        };
    } else
    {
        opts.postCompileProcess = "";
    }

    WindowManager::Get().AddModalWindow<CompileProgressWindow>(opts);
}

const Window::WindowProperties &MapCompileWindow::GetProperties() const
{
    return properties;
}

void MapCompileWindow::Render()
{
    ImGui::SeparatorText("Compile Mode");
    if (ImGui::RadioButton("Full (Slow!)", compileMode == CompileMode::FULL))
    {
        compileMode = CompileMode::FULL;
    }
    if (ImGui::RadioButton("Normal", compileMode == CompileMode::NORMAL))
    {
        compileMode = CompileMode::NORMAL;
    }
    if (ImGui::RadioButton("Fast", compileMode == CompileMode::FAST))
    {
        compileMode = CompileMode::FAST;
    }
    if (ImGui::RadioButton("Skip Lighting", compileMode == CompileMode::SKIP_LIGHTING))
    {
        compileMode = CompileMode::SKIP_LIGHTING;
    }
    ImGui::SeparatorText("Debug Options");
    ImGui::Checkbox("Verbose Logging", &verbose);
    ImGui::SeparatorText("Game Options");
    ImGui::Checkbox("Play after compile", &playMap);
    ImGui::Dummy(ImVec2(-1, 8));
    if (ImGui::Button("Compile"))
    {
        StartCompile();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
    {
        RequestClose();
    }
}
