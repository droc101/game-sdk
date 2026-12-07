//
// Created by droc101 on 11/18/25.
//

#ifndef GAME_SDK_MAPCOMPILEWINDOW_H
#define GAME_SDK_MAPCOMPILEWINDOW_H

#include <cstdint>
#include <game_sdk/Window.h>
#include <string>

class MapCompileWindow final: public Window
{
    protected:
        void Render() override;
        [[nodiscard]] const WindowProperties &GetProperties() const override;

    private:
        enum class CompileMode : uint8_t
        {
            SKIP_LIGHTING,
            FAST,
            NORMAL,
            FULL,
        };

        WindowProperties properties = {
            .title = "Compile Map",
            .defaultSize = glm::ivec2(250, 290),
            .icon = "",
            .defaultFlags = 0,
            .defaultImguiWindow = true,
        };

        CompileMode compileMode = CompileMode::NORMAL;
        bool verbose = false;
        bool playMap = true;
        std::string gameDir{};

        void StartCompile();
};


#endif //GAME_SDK_MAPCOMPILEWINDOW_H
