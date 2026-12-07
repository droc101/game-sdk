//
// Created by droc101 on 7/23/25.
//

#pragma once

#include <cstdint>
#include <libassets/asset/Asset.h>
#include <libassets/util/DataWriter.h>
#include <libassets/util/Error.h>
#include <string>

class ShaderAsset final: public Asset
{
    public:

        enum class ShaderType : uint8_t
        {
            SHADER_TYPE_FRAGMENT,
            SHADER_TYPE_VERTEX,
            SHADER_TYPE_COMPUTE,
            SHADER_TYPE_INCLUDE_ONLY_HEADER,
        };

        ShaderAsset();

        ShaderType type;

        static constexpr std::string SHADER_ASSET_EXTENSION = "gshd";

        void Reset() override;

        [[nodiscard]] Error SaveToBuffer(DataWriter &writer) const override;
        void SaveToBufferEx(DataWriter &writer) const;

        [[nodiscard]] Error SaveToAssetEx(const std::string &filePath) const;

        [[nodiscard]] Error Import(const std::string &filePath) override;

        [[nodiscard]] AssetType GetAssetType() const override;
        [[nodiscard]] uint8_t GetAssetTypeVersion() const override;

    private:
        static constexpr uint8_t SHADER_ASSET_VERSION = 3;

        std::string glsl;
};
