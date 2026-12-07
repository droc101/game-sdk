//
// Created by droc101 on 8/21/26.
//

#include "ShdeditWindow.h"
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <format>
#include <game_sdk/DialogFilters.h>
#include <game_sdk/SharedMgr.h>
#include <game_sdk/Window.h>
#include <game_sdk/WindowManager.h>
#include <game_sdk/windows/CompileProgressWindow.h>
#include <imgui.h>
#include <iterator>
#include <libassets/util/Error.h>
#include <libassets/util/SearchPathManager.h>
#include <misc/cpp/imgui_stdlib.h>
#include <string>
#include <vector>

bool ShdeditWindow::Init()
{
    if (WindowManager::Get().GetArgumentParser().HasFlagWithValue("--output-directory"))
    {
        OutPathCallback(WindowManager::Get().GetArgumentParser().GetFlagValue("--output-directory"));
    }

    replicateFolderStructure = WindowManager::Get().GetArgumentParser().HasFlagWithValue("--base-directory");
    if (replicateFolderStructure)
    {
        BasePathCallback(WindowManager::Get().GetArgumentParser().GetFlagValue("--base-directory"));
    }

    if (WindowManager::Get().GetArgumentParser().HasFlagWithValue("--source-file"))
    {
        SelectCallback({WindowManager::Get().GetArgumentParser().GetFlagValue("--source-file")});
    } else if (WindowManager::Get().GetArgumentParser().HasFlagWithValue("--source-directory"))
    {
        const std::string &dir = WindowManager::Get().GetArgumentParser().GetFlagValue("--source-directory");
        if (!replicateFolderStructure)
        {
            replicateFolderStructure = true;
            BasePathCallback(dir);
        }
        AddFolderCallback(dir);
    }

    return true;
}

const Window::WindowProperties &ShdeditWindow::GetProperties() const
{
    return properties;
}

void ShdeditWindow::SelectCallback(const std::vector<std::string> &paths)
{
    for (const std::string &file: paths)
    {
        if (std::ranges::find(files, file) == files.end())
        {
            files.emplace_back(file);
        }
    }
}

void ShdeditWindow::OutPathCallback(const std::string &path)
{
    outputFolder = path;
}

void ShdeditWindow::BasePathCallback(const std::string &path)
{
    sourcesBaseFolder = path;
}

void ShdeditWindow::AddFolderCallback(const std::string &folder)
{
    const std::vector<std::string> vertexSources = SearchPathManager::ScanFolder(folder, ".vert", true);
    const std::vector<std::string> fragmentSources = SearchPathManager::ScanFolder(folder, ".frag", true);
    const std::vector<std::string> computeSources = SearchPathManager::ScanFolder(folder, ".comp", true);
    const std::vector<std::string> headerSources = SearchPathManager::ScanFolder(folder, ".inc.glsl", true);

    std::vector<std::string> sourcePaths{};
    sourcePaths.reserve(vertexSources.size() + fragmentSources.size() + computeSources.size() + headerSources.size());
    std::ranges::copy(vertexSources, std::back_inserter(sourcePaths));
    std::ranges::copy(fragmentSources, std::back_inserter(sourcePaths));
    std::ranges::copy(computeSources, std::back_inserter(sourcePaths));
    std::ranges::copy(headerSources, std::back_inserter(sourcePaths));

    for (std::string &path: sourcePaths)
    {
        if (folder.ends_with('/') || folder.ends_with('\\'))
        {
            path = folder + path;
        } else
        {
            path = folder + '/' + path;
        }
    }

    std::ranges::sort(sourcePaths, [](const std::string &a, const std::string &b) {
        return std::filesystem::path(a).filename().string() < std::filesystem::path(b).filename().string();
    });

    SelectCallback(sourcePaths);
}

Error ShdeditWindow::Execute()
{
    if (!std::filesystem::is_directory(outputFolder))
    {
        return Errors::INVALID_DIRECTORY;
    }

    CompileProgressWindow::CompileOptions opts{};
    opts.compileProcess = SDL_GetBasePath();
    opts.compileProcess += "shdcomp";
#ifdef WIN32
    opts.compileProcess += ".exe";
#endif

    opts.compileArguments = {
        "--no-ansi",
        "--output-directory=" + outputFolder,
    };

    if (replicateFolderStructure)
    {
        opts.compileArguments.push_back("--base-directory=" + sourcesBaseFolder);
    }

    for (const std::string & file : files)
    {
        opts.compileArguments.push_back("--source-file=" + file);
    }

    opts.postCompileProcess = "";

    WindowManager::Get().AddModalWindow<CompileProgressWindow>(opts);

    return Errors::OK;
}

void ShdeditWindow::Render()
{
    if (ImGui::BeginMainMenuBar())
    {
        if (ImGui::BeginMenu("File"))
        {
            if (ImGui::MenuItem("Quit", "Alt+F4"))
            {
                RequestClose();
            }
            ImGui::EndMenu();
        }
        SharedMgr::Get().SharedMenuUI("shdedit");
        ImGui::EndMainMenuBar();
    }

    ImGui::Text("Output folder");
    ImGui::PushItemWidth(-ImGui::GetStyle().WindowPadding.x - 40);
    ImGui::InputText("##outFolder", &outputFolder);
    ImGui::SameLine();
    if (ImGui::Button("...", ImVec2(40, 0)))
    {
        OpenFolderDialog(FILE_DIALOG_CALLBACK(OutPathCallback));
    }

    ImGui::Checkbox("Replicate source code folder structure", &replicateFolderStructure);
    ImGui::BeginDisabled(!replicateFolderStructure);
    ImGui::PushItemWidth(-ImGui::GetStyle().WindowPadding.x - 40);
    ImGui::InputTextWithHint("##sourcesBaseFolder", "Source code folder", &sourcesBaseFolder);
    ImGui::SameLine();
    if (ImGui::Button("...##2", ImVec2(40, 0)))
    {
        OpenFolderDialog(FILE_DIALOG_CALLBACK(BasePathCallback));
    }
    ImGui::EndDisabled();

    ImGui::Dummy({1, 3});
    ImGui::Separator();
    ImGui::Dummy({1, 3});

    ImGui::Text("Source files");
    ImGui::SameLine();
    ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x - 80 - 80 - ImGui::GetStyle().WindowPadding.x * 2, 0));
    ImGui::SameLine();
    if (ImGui::Button("Add##src", ImVec2(80, 0)))
    {
        OpenMultiFileDialog(MULTI_FILE_DIALOG_CALLBACK(SelectCallback), DialogFilters::GLSL_FILTERS);
    }
    ImGui::SameLine();
    if (ImGui::Button("Add Folder##src", ImVec2(80, 0)))
    {
        OpenFolderDialog(FILE_DIALOG_CALLBACK(AddFolderCallback));
    }
    if (ImGui::BeginChild("##picker", ImVec2(-1, -40), ImGuiChildFlags_Borders, 0))
    {
        const ImVec2 availSize = ImGui::GetContentRegionAvail();
        if (ImGui::BeginTable("fileTable", 2, ImGuiTableFlags_ScrollY, availSize))
        {
            ImGui::TableSetupColumn("Path", ImGuiTableColumnFlags_NoSort | ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("",
                                    ImGuiTableColumnFlags_NoSort | ImGuiTableColumnFlags_WidthFixed,
                                    40 + ImGui::GetStyle().WindowPadding.x);
            ImGui::TableHeadersRow();
            for (size_t i = 0; i < files.size(); i++)
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushItemWidth(-1);

                std::string filename = files.at(i);
                if (replicateFolderStructure)
                {
                    if (filename.starts_with(sourcesBaseFolder) && !sourcesBaseFolder.empty())
                    {
                        filename = filename.substr(sourcesBaseFolder.length());
                    } else
                    {
                        ImGui::TextColored({1, 0, 0, 1}, "(outside of source tree)");
                        ImGui::SameLine();
                    }
                } else
                {
                    filename = std::filesystem::path(filename).filename().string();
                }

                ImGui::PushFont(GetMonospaceFont(), 0.0f);
                ImGui::Text("%s", filename.c_str());
                ImGui::PopFont();
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("%s", files.at(i).c_str());
                }
                ImGui::TableNextColumn();

                if (ImGui::Button(std::format("Del##src{}", i).c_str(), ImVec2(40, 0)))
                {
                    files.erase(files.begin() + static_cast<ptrdiff_t>(i));
                }
            }
            ImGui::EndTable();
        }

        ImGui::EndChild();
    }

    ImGui::Dummy({1, 8});

    if (ImGui::Button("Compile", ImVec2(-1, 0)))
    {
        if (outputFolder.empty())
        {
            ErrorMessage("The output directory must be specified.", "Error");
        } else if (files.empty())
        {
            ErrorMessage("No source files provided", "Error");
        } else
        {
            const Error e = Execute();
            if (!e.Ok())
            {
                ErrorMessage(std::format("Failed to save shaders: {}", e));
            }
        }
    }
}
