#include "SurfaceCsvImporter.h"

#include <QFile>
#include <QStringList>
#include <QTextStream>

#include <cstdlib>
#include <stdexcept>

namespace finterm::surface {

// ---- Generic CSV parser ----
std::vector<std::vector<std::string>> parse_csv_file(const QString& path, std::string& out_error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        out_error = "Cannot open file: " + path.toStdString();
        return {};
    }
    std::vector<std::vector<std::string>> rows;
    QTextStream in(&file);
    bool first = true;
    while (!in.atEnd()) {
        QString line = in.readLine().trimmed();
        if (line.isEmpty())
            continue;
        if (first) {
            first = false;
            continue;
        } // skip header
        QStringList parts = line.split(',');
        std::vector<std::string> row;
        for (const QString& p : parts)
            row.push_back(p.trimmed().toStdString());
        rows.push_back(row);
    }
    if (rows.empty())
        out_error = "No data rows found";
    return rows;
}

static float to_f(const std::string& s) {
    try {
        return std::stof(s);
    } catch (...) {
        return 0.0f;
    }
}
static int to_i(const std::string& s) {
    try {
        return std::stoi(s);
    } catch (...) {
        return 0;
    }
}

// ---- Vol Surface: strike, dte, iv ----
bool load_vol_surface(const std::vector<std::vector<std::string>>& rows, VolatilitySurfaceData& out, std::string& err) {
    if (rows.empty() || rows[0].size() < 3) {
        err = "Need columns: strike,dte,iv";
        return false;
    }
    out = {};
    std::vector<float> strikes_seen;
    std::vector<int> dtes_seen;
    std::map<std::pair<int, float>, float> data_map;
    for (const auto& r : rows) {
        float strike = to_f(r[0]);
        int dte = to_i(r[1]);
        float iv = to_f(r[2]);
        if (std::find(strikes_seen.begin(), strikes_seen.end(), strike) == strikes_seen.end())
            strikes_seen.push_back(strike);
        if (std::find(dtes_seen.begin(), dtes_seen.end(), dte) == dtes_seen.end())
            dtes_seen.push_back(dte);
        data_map[{dte, strike}] = iv;
    }
    std::sort(strikes_seen.begin(), strikes_seen.end());
    std::sort(dtes_seen.begin(), dtes_seen.end());
    out.strikes = strikes_seen;
    out.expirations = dtes_seen;
    for (int dte : out.expirations) {
        std::vector<float> row;
        for (float s : out.strikes)
            row.push_back(data_map[{dte, s}]);
        out.z.push_back(row);
    }
    return true;
}

// ---- Greeks: same format as vol but greek_name differs ----
bool load_greeks_surface(const std::vector<std::vector<std::string>>& rows, GreeksSurfaceData& out, std::string& err,
                         const std::string& greek_name) {
    VolatilitySurfaceData tmp;
    if (!load_vol_surface(rows, tmp, err))
        return false;
    out.strikes = tmp.strikes;
    out.expirations = tmp.expirations;
    out.z = tmp.z;
    out.greek_name = greek_name;
    return true;
}

} // namespace finterm::surface
