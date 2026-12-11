#pragma once

#include <string>

namespace space {
namespace service {
class PlaylistService;
class ServiceManager;
} // namespace service

namespace playlist {

/// The enabled PlaylistService that hosts the playlist `uri`: of those
/// whose matchUri() is above 0, the highest (the first registered on a tie).
/// nullptr when none does.
service::PlaylistService* playlistServiceFor(const service::ServiceManager& services, const std::string& uri);

} // namespace playlist
} // namespace space
