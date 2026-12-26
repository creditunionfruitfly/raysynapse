// Linked only where stage.cmake names `raysynapse_weather`. See parts.hpp.
#include "weather.hpp"

extern "C" {
extern const int raysynapse_weather;
}
[[gnu::used]] const int raysynapse_weather = [] { // Unused, the linker would drop it and with it what runs before main().
    engine::webgpu::makeWeather = []() -> std::unique_ptr<engine::webgpu::WeatherPart> { return std::make_unique<engine::webgpu::WeatherPass>(); };
    return 1;
}();
