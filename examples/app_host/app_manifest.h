/* app.manifest.json / package.json#appHost discovery and validation (v1). */
#ifndef AGAVE_APP_MANIFEST_H
#define AGAVE_APP_MANIFEST_H

#include "app_json.h"

#include <string>

namespace apphost {

struct CapabilitySet {
    Json raw = Json::makeObject(); /* service -> true | [method, ...] */

    bool allows(const std::string& module, const std::string& method) const;
    bool isSubsetOf(const CapabilitySet& parent, std::string* why = NULL) const;
};

enum WindowFrameMode {
    WindowFrameCustom = 0,
    WindowFrameSystem = 1
};

struct HostManifest {
    bool hasWindow = false;
    std::string id;
    std::string name;
    std::string version;
    std::string main;        /* relative path or empty */
    bool hasWeb = false;     /* manifest "web" object present */
    std::string webRoot;     /* relative directory hosted at the virtual origin */
    std::string windowEntry; /* relative path */
    std::string windowTitle;
    std::string windowIcon;  /* relative path, png/ico */
    std::string windowBackground; /* #RRGGBB */
    int width = 1120;
    int height = 720;
    int minWidth = 0;
    int minHeight = 0;
    WindowFrameMode windowFrame = WindowFrameCustom;
    bool windowResizable = true;
    bool windowMinimizable = true;
    bool windowMaximizable = true;
    bool windowClosable = true;
    int apiVersion = 1;
    bool singleInstance = false;
    int quitTimeoutMs = 5000;
    CapabilitySet capabilities;
};

enum ManifestResult {
    ManifestLegacy = 0,
    ManifestNewStyle = 1,
    ManifestError = 2
};

/* Discovery order: app.manifest.json, then package.json#appHost, then legacy.
 * A present-but-invalid manifest is an error (never a silent fallback).
 * `parsePackageMeta` lets the caller still populate legacy version/name. */
ManifestResult discoverHostManifest(const std::string& appDir,
                                    HostManifest* out,
                                    std::string* error);

/* Validate a relative path with forward slashes; rejects absolute paths,
 * drive prefixes and any ".." segment. */
bool normalizeRelativeEntry(const std::string& input, std::string* out,
                            std::string* error);

} // namespace apphost

#endif