#pragma once

#include <cstddef>
#include <string_view>

struct EmbeddedResource {
    const unsigned char* data;
    std::size_t size;
    const char* mimeType;
};

const EmbeddedResource* findResource(std::string_view path);
