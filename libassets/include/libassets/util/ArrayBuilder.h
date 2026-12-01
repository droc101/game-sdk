//
// Created by NBT22 on 12/1/26.
//

#pragma once

#include <array>
#include <cstddef>
#include <utility>

template<typename T, size_t LENGTH> struct ArrayBuilder
{
        template<typename... Args> static std::array<T, LENGTH> Build(Args &&...args)
        {
            return ([&]<size_t... INDICES>(std::index_sequence<INDICES...>) {
                return std::array<T, LENGTH>{((void)INDICES, T(std::forward<Args>(args)...))...};
            }(std::make_index_sequence<LENGTH>{}));
        }
};
