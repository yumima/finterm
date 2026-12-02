#pragma once
#include "SurfaceTypes.h"

#include <QString>

#include <string>
#include <vector>

namespace finterm::surface {

// Parse a CSV file into rows of string columns
std::vector<std::vector<std::string>> parse_csv_file(const QString& path, std::string& out_error);

// CSV loaders for the surfaces the screen imports
bool load_vol_surface(const std::vector<std::vector<std::string>>& rows, VolatilitySurfaceData& out, std::string& err);
bool load_greeks_surface(const std::vector<std::vector<std::string>>& rows, GreeksSurfaceData& out, std::string& err,
                         const std::string& greek_name);

} // namespace finterm::surface
