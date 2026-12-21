# .fspack packs: manifest model and validation.
# Zip I/O (libzip), JSON (nlohmann/json) and signatures (libsodium) land in milestone 4.
add_library(freestudio_packages PackManifest.cpp)
add_library(freestudio::packages ALIAS freestudio_packages)
target_include_directories(freestudio_packages PUBLIC include)
