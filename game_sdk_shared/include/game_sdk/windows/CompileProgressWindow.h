//
// Created by droc101 on 12/7/26.
//

#ifndef GAME_SDK_COMPILEPROGRESSWINDOW_H
#define GAME_SDK_COMPILEPROGRESSWINDOW_H

#include <game_sdk/Window.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_video.h>
#include <string>
#include <vector>

class CompileProgressWindow final: public Window
{
    public:
        struct CompileOptions
        {
                std::string compileProcess;
                std::vector<std::string> compileArguments;

                std::string postCompileProcess;
                std::vector<std::string> postCompileArguments;
        };

        explicit CompileProgressWindow(const CompileOptions &opts);

    protected:
        bool Init() override;
        void Destroy() override;
        void Render() override;
        [[nodiscard]] const WindowProperties &GetProperties() const override;

    private:
        WindowProperties properties = {
            .title = "Compile Progress",
            .defaultSize = glm::ivec2(900, 640),
            .icon = "",
            .defaultFlags = SDL_WINDOW_RESIZABLE,
            .defaultImguiWindow = true,
        };

        SDL_Process *compilerProcess = nullptr;
        SDL_IOStream *compilerOutputStream = nullptr;
        SDL_IOStream *compilerErrorStream = nullptr;
        std::string log{};
        CompileOptions opts{};

        void SaveLog(const std::string &path) const;
        void ProcessCompilerOutput();

        void ProcessIOStream(SDL_IOStream **stream);
        void FinishIOSteam(SDL_IOStream **stream);
};


#endif //GAME_SDK_COMPILEPROGRESSWINDOW_H
