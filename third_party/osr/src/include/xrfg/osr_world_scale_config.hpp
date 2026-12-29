#pragma once
#include "xrfg/osr_pose_camera.hpp"
#include <filesystem>
namespace xrfg {
struct OsrGameCameraConfig { float world_scale{}; OsrProducerCameraAxes axes{OsrProducerCameraAxes::view}; };
inline OsrGameCameraConfig osr_game_camera_config_from_ini(const std::filesystem::path&) noexcept { return {1.0F, OsrProducerCameraAxes::view}; }
}
