#include "QdlessGdalRasterSource.h"
#include <boost/regex.hpp>
#include <gis/SpatialReference.h>
#include <newbase/NFmiArea.h>
#include <newbase/NFmiEnumConverter.h>
#include <newbase/NFmiParameterName.h>
#include <newbase/NFmiPoint.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cpl_conv.h>
#include <cpl_error.h>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <gdal_priv.h>
#include <initializer_list>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace Qdless
{
namespace
{
// Parse "YYYYMMDDhhmm" or "YYYYMMDDhhmmss" → NFmiMetTime (UTC). Returns
// std::nullopt on failure so callers can chain fallbacks — a default
// NFmiMetTime is the *current* time, not a year-0 sentinel, so it can't
// itself signal "no value".
std::optional<NFmiMetTime> parseUtcStamp(const std::string& s)
{
  if (s.size() < 12) return std::nullopt;
  try
  {
    short yy = static_cast<short>(std::stoi(s.substr(0, 4)));
    short mm = static_cast<short>(std::stoi(s.substr(4, 2)));
    short dd = static_cast<short>(std::stoi(s.substr(6, 2)));
    short h = static_cast<short>(std::stoi(s.substr(8, 2)));
    short mi = static_cast<short>(std::stoi(s.substr(10, 2)));
    short se = (s.size() >= 14) ? static_cast<short>(std::stoi(s.substr(12, 2))) : 0;
    // 1-minute time step — NFmiMetTime's 60-minute default snaps
    // sub-hourly timestamps to the nearest hour. NearestMetTime also
    // hardcodes SetSec(0); re-apply seconds afterwards.
    NFmiMetTime r(yy, mm, dd, h, mi, /*sec=*/0, /*timeStep=*/1);
    r.SetSec(se);
    return r;
  }
  catch (...)
  {
    return std::nullopt;
  }
}

NFmiMetTime parseTimeFromName(const std::string& filename)
{
  const std::string base = std::filesystem::path(filename).filename().string();
  // Nowcast / forecast rasters often lead with TWO timestamps,
  // `<origin>_<validtime>_<product>.tif` (e.g. FMI-PPN radar). When both are
  // present the second is the valid time we want to animate on; prefer it.
  static const boost::regex re2(R"(^(\d{12,14})_(\d{12,14})_)");
  boost::smatch m2;
  if (boost::regex_search(base, m2, re2))
    if (auto t = parseUtcStamp(m2[2])) return *t;
  // Otherwise match a single 12- or 14-digit timestamp anywhere in the
  // basename so files named `<prefix>_<timestamp>_<suffix>.tif` work the
  // same as those with the timestamp at the start.
  static const boost::regex re(R"((\d{12,14}))");
  boost::smatch m;
  if (boost::regex_search(base, m, re))
    if (auto t = parseUtcStamp(m[1])) return *t;
  std::error_code ec;
  auto ftime = std::filesystem::last_write_time(filename, ec);
  if (ec) return NFmiMetTime();
  const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
      ftime - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
  const auto t = std::chrono::system_clock::to_time_t(sctp);
  std::tm utc{};
  gmtime_r(&t, &utc);
  return NFmiMetTime(static_cast<short>(utc.tm_year + 1900),
                     static_cast<short>(utc.tm_mon + 1),
                     static_cast<short>(utc.tm_mday),
                     static_cast<short>(utc.tm_hour),
                     static_cast<short>(utc.tm_min),
                     static_cast<short>(utc.tm_sec));
}

std::string extractLabel(const std::string& filename)
{
  std::string base = std::filesystem::path(filename).stem().string();
  // Strip one or two leading timestamps (`<origin>_<valid>_<label>`).
  static const boost::regex re(R"(^(?:\d{12,14}_){1,2}(.*)$)");
  boost::smatch m;
  if (boost::regex_search(base, m, re)) return m[1];
  return base;
}

// Parse a GDAL_METADATA-style XML blob into (name → {value, unit}). Format:
//   <GDALMetadata><Item name="..." [unit="..."] [format="..."]>VALUE</Item>...</GDALMetadata>
// We don't bring in a full XML parser — the format is rigid and produced by
// a single GDAL writer, so a regex on Item elements is robust enough. The
// only quirk handled is unescaping the standard XML entities GDAL emits.
struct MetaItem
{
  std::string value;
  std::string unit;
};

std::string unescapeXml(std::string s)
{
  static const std::pair<std::string, std::string> kEntities[] = {
      {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}};
  for (const auto& [from, to] : kEntities)
  {
    std::string::size_type pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos)
    {
      s.replace(pos, from.size(), to);
      pos += to.size();
    }
  }
  return s;
}

std::map<std::string, MetaItem> parseGdalMetadata(const std::string& xml)
{
  std::map<std::string, MetaItem> out;
  if (xml.empty()) return out;
  // Match `<Item name="…"  unit="…">value</Item>` with optional unit.
  // Using a relaxed pattern: name attr is required; unit is captured if
  // present anywhere in the open tag; value is everything until </Item>.
  static const boost::regex itemRe(
      R"(<Item\s+([^>]*?)>([^<]*)</Item>)", boost::regex::ECMAScript);
  // Use a custom raw-string delimiter (`x`) so the regex's literal `"` and
  // `)` don't collide with the closing `)"` of an unadorned raw string.
  static const boost::regex nameRe(R"x(name="([^"]*)")x");
  static const boost::regex unitRe(R"x(unit="([^"]*)")x");
  auto begin = boost::sregex_iterator(xml.begin(), xml.end(), itemRe);
  for (auto it = begin; it != boost::sregex_iterator(); ++it)
  {
    const std::string attrs = (*it)[1].str();
    const std::string value = unescapeXml((*it)[2].str());
    boost::smatch nm;
    if (!boost::regex_search(attrs, nm, nameRe)) continue;
    MetaItem mi;
    mi.value = value;
    boost::smatch um;
    if (boost::regex_search(attrs, um, unitRe)) mi.unit = um[1].str();
    out[nm[1].str()] = std::move(mi);
  }
  return out;
}

// FMI's "Quantity" field is a long human label (e.g. "Precipitation
// accumulation"). Map it to a newbase ID when the match is unambiguous.
int quantityToParamId(const std::string& quantity)
{
  std::string q = quantity;
  std::transform(q.begin(), q.end(), q.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  if (q.find("precipitation accumulation") != std::string::npos ||
      q.find("precipitation amount") != std::string::npos ||
      q.find("rainfall accumulation") != std::string::npos)
    return kFmiPrecipitationAmount;
  if (q.find("precipitation rate") != std::string::npos ||
      q.find("rainfall rate") != std::string::npos)
    return kFmiPrecipitationRate;
  if (q.find("reflectivity") != std::string::npos) return kFmiReflectivity;
  if (q.find("echo top") != std::string::npos) return kFmiEchoTop;
  if (q.find("radial velocity") != std::string::npos) return kFmiRadialVelocity;
  return 0;
}

int labelToParamId(const std::string& label)
{
  if (label.find("rr1h") != std::string::npos || label.find("rr3h") != std::string::npos ||
      label.find("rr12h") != std::string::npos || label.find("rr24h") != std::string::npos ||
      label.find("rrate") != std::string::npos)
    return kFmiPrecipitationAmount;
  if (label.find("dbz") != std::string::npos || label.find("refl") != std::string::npos)
    return kFmiReflectivity;
  return 0;
}

// The first non-empty value among the candidate metadata keys
std::string firstMetadataItem(GDALDataset* ds, std::initializer_list<const char*> keys)
{
  for (const char* k : keys)
    if (const char* v = ds->GetMetadataItem(k); v != nullptr && *v != '\0')
      return v;
  return {};
}

// Parse a double into out and set has, leave both untouched if the text is
// empty or not a number
void parseDoubleInto(const std::string& text, double& out, bool& has)
{
  if (text.empty())
    return;
  try
  {
    out = std::stod(text);
    has = true;
  }
  catch (...)
  {
  }
}

// Forecast reference (origin) time, when the producer records it
// separately from the valid time (ODIM `Timestamp`, or the first of two
// leading filename stamps)
std::optional<NFmiMetTime> originTimeOf(const std::string& timestamp, const std::string& filename)
{
  if (auto ot = parseUtcStamp(timestamp))
    return ot;
  const std::string base = std::filesystem::path(filename).filename().string();
  static const boost::regex re2(R"(^(\d{12,14})_(\d{12,14})_)");
  boost::smatch m2;
  if (boost::regex_search(base, m2, re2))
    return parseUtcStamp(m2[1]);
  return std::nullopt;
}

// Parameter id from the filename label: the label table, then the newbase name
int labelParamId(const std::string& label)
{
  int paramId = labelToParamId(label);
  if (paramId == 0)
  {
    NFmiEnumConverter conv;
    int id = conv.ToEnum(label.c_str());
    if (id != 0) paramId = id;
  }
  return paramId;
}

// Parameter name: the newbase name of the id, else the label, else "Value"
std::string paramNameOf(int paramId, const std::string& label)
{
  if (paramId != 0)
  {
    NFmiEnumConverter conv;
    return conv.ToString(paramId);
  }
  return label.empty() ? std::string{"Value"} : label;
}

// Gain / offset / nodata / undetect from the GDAL_METADATA items, then the
// ODIM flat metadata, then the band nodata value
void readValueScaling(GDALDataset* ds,
                      const std::map<std::string, MetaItem>& meta,
                      double& gain,
                      double& offset,
                      double& nodata,
                      bool& hasNodata,
                      double& undetect,
                      bool& hasUndetect)
{
  auto metaItem = [&](std::initializer_list<const char*> keys)
  { return firstMetadataItem(ds, keys); };
  auto fetchDouble = [&](const char* key, double& out, bool& has)
  {
    if (auto it = meta.find(key); it != meta.end())
      parseDoubleInto(it->second.value, out, has);
  };
  bool hasGain = false;
  bool hasOffset = false;
  fetchDouble("Gain", gain, hasGain);
  fetchDouble("Offset", offset, hasOffset);
  fetchDouble("Nodata", nodata, hasNodata);
  fetchDouble("Undetect", undetect, hasUndetect);
  // ODIM flat-metadata fallback (FMI-PPN radar): apply gain/offset linear
  // scaling and nodata/undetect sentinels so values come out in physical
  // units (e.g. rain rate mm/h) rather than raw packed integers.
  auto fetchMetaDouble = [&](std::initializer_list<const char*> keys, double& out, bool& has)
  {
    if (!has)
      parseDoubleInto(metaItem(keys), out, has);
  };
  fetchMetaDouble({"dataset1_data1_what_gain", "what_gain"}, gain, hasGain);
  fetchMetaDouble({"dataset1_data1_what_offset", "what_offset"}, offset, hasOffset);
  fetchMetaDouble({"dataset1_data1_what_nodata", "what_nodata"}, nodata, hasNodata);
  fetchMetaDouble({"dataset1_data1_what_undetect", "what_undetect"}, undetect,
                  hasUndetect);
  if (!hasGain) gain = 1.0;
  if (!hasOffset) offset = 0.0;

  // Fall back to band-level GDAL nodata if metadata didn't supply one.
  if (!hasNodata)
  {
    int has = 0;
    double v = ds->GetRasterBand(1)->GetNoDataValue(&has);
    if (has)
    {
      nodata = v;
      hasNodata = true;
    }
  }
}

// Raw values scaled to physical units, nodata and undetect as NaN
std::vector<float> scaledValues(const std::vector<float>& raw,
                                double gain,
                                double offset,
                                bool hasNodata,
                                double nodata,
                                bool hasUndetect,
                                double undetect)
{
  std::vector<float> values(raw.size());
  const float nan = std::numeric_limits<float>::quiet_NaN();
  for (std::size_t i = 0; i < raw.size(); ++i)
  {
    const double v = raw[i];
    if ((hasNodata && v == nodata) || (hasUndetect && v == undetect))
      values[i] = nan;
    else
      values[i] = static_cast<float>(gain * v + offset);
  }
  return values;
}

// Param naming: prefer the "Quantity" attribute (human-readable, with an
// explicit unit), then the ODIM quantity, fall back to filename label, fall
// back to "Value". units is left untouched unless "Quantity" gives one.
void resolveParamNaming(const std::map<std::string, MetaItem>& meta,
                        const std::string& odimQuantity,
                        const std::string& label,
                        std::string& name,
                        std::string& units,
                        int& id)
{
  if (auto it = meta.find("Quantity"); it != meta.end())
  {
    name = it->second.value;
    units = it->second.unit;
    id = quantityToParamId(name);
  }
  else if (!odimQuantity.empty())
  {
    name = odimQuantity;
    id = quantityToParamId(odimQuantity);
  }
  else
  {
    id = labelParamId(label);
    name = paramNameOf(id, label);
  }
}

// The raster's own spatial reference, or WGS84 (set into assumedWgs84) for a
// plainly geographic extent without one
const OGRSpatialReference* rasterSpatialRef(GDALDataset* ds,
                                            OGRSpatialReference& assumedWgs84,
                                            double minX,
                                            double maxX,
                                            double minY,
                                            double maxY,
                                            const std::string& filename)
{
  const OGRSpatialReference* osr = ds->GetSpatialRef();
  if (!osr)
  {
    // CF NetCDF (and some bare GeoTIFFs) carry only a lon/lat geotransform
    // with no embedded CRS. If the extent is plainly geographic (degrees),
    // assume WGS84 so the regular lat/lon grid still renders; otherwise we
    // have no way to georeference it.
    const bool geographic =
        minX >= -360.0 && maxX <= 360.0 && minY >= -90.001 && maxY <= 90.001;
    if (!geographic)
      throw std::runtime_error("no projection and non-geographic extent: " + filename);
    assumedWgs84.SetWellKnownGeogCS("WGS84");
    assumedWgs84.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    return &assumedWgs84;
  }
  return osr;
}
}  // namespace

GdalRasterSource::GdalRasterSource(const std::string& filename) : itsFilename(filename)
{
  GDALAllRegister();
  auto* ds = static_cast<GDALDataset*>(GDALOpen(filename.c_str(), GA_ReadOnly));
  if (!ds)
    throw std::runtime_error("GDAL failed to open: " + filename + ": " + CPLGetLastErrorMsg());
  struct Guard
  {
    GDALDataset* p;
    ~Guard() { if (p) GDALClose(p); }
    explicit Guard(GDALDataset* ds) : p(ds) {}
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;
  } guard{ds};

  if (GDALDriver* drv = ds->GetDriver())
    if (const char* name = GDALGetDriverShortName(drv))
      itsFormat = name;

  itsNx = static_cast<std::size_t>(ds->GetRasterXSize());
  itsNy = static_cast<std::size_t>(ds->GetRasterYSize());
  if (itsNx == 0 || itsNy == 0) throw std::runtime_error("empty raster: " + filename);

  double gt[6] = {};
  if (ds->GetGeoTransform(gt) != CE_None)
    throw std::runtime_error("no geotransform: " + filename);
  if (std::abs(gt[2]) > 1e-9 || std::abs(gt[4]) > 1e-9)
    throw std::runtime_error("rotated GeoTIFFs are not supported: " + filename);
  itsOriginX = gt[0];
  itsPixelW = gt[1];
  itsOriginY = gt[3];
  itsPixelH = gt[5];

  const double x0 = itsOriginX;
  const double y0 = itsOriginY;
  const double x1 = itsOriginX + static_cast<double>(itsNx) * itsPixelW;
  const double y1 = itsOriginY + static_cast<double>(itsNy) * itsPixelH;
  const double minX = std::min(x0, x1);
  const double maxX = std::max(x0, x1);
  const double minY = std::min(y0, y1);
  const double maxY = std::max(y0, y1);

  OGRSpatialReference assumedWgs84;
  const OGRSpatialReference* osr =
      rasterSpatialRef(ds, assumedWgs84, minX, maxX, minY, maxY, filename);
  char* wkt = nullptr;
  osr->exportToWkt(&wkt);
  if (wkt) { itsWkt = wkt; CPLFree(wkt); }
  Fmi::SpatialReference sr(*osr);
  // CreateFromBBox computes corner lat/lons internally; for projections
  // whose valid latitude range falls inside the raster bbox (TM35FIN over
  // a 7700×7700 km canvas reaches latitudes PROJ rejects) PROJ logs to
  // stderr. Silence that — we'll discover any genuine projection failure
  // through the null check below.
  CPLPushErrorHandler(CPLQuietErrorHandler);
  itsArea.reset(NFmiArea::CreateFromBBox(sr, NFmiPoint(minX, minY), NFmiPoint(maxX, maxY)));
  CPLPopErrorHandler();
  if (!itsArea) throw std::runtime_error("failed to construct projection for " + filename);

  // FMI radar GeoTIFFs (and many other producer outputs) carry an XML blob
  // in TIFF tag 42112 — `Observation time`, `Quantity`, `Gain`, `Offset`,
  // `Nodata`, `Undetect`. GDAL does NOT split this into individual metadata
  // items, so we read the raw key and parse it ourselves.
  std::map<std::string, MetaItem> meta;
  if (const char* blob = ds->GetMetadataItem("GDAL_METADATA"))
    meta = parseGdalMetadata(blob);

  // Some producers (FMI-PPN radar nowcasts via Rack) don't use the
  // GDAL_METADATA XML blob; they expose flat ODIM-style metadata items
  // (`dataset1_data1_what_gain`, `ForecastTimestamp`, ...). Helper to read
  // the first non-empty value among a list of candidate keys.
  auto metaItem = [&](std::initializer_list<const char*> keys)
  { return firstMetadataItem(ds, keys); };

  // Reading order for valid time:
  //   1. <Item name="Observation time"> — preferred, authoritative
  //   2. ODIM `ForecastTimestamp` (nowcast valid time)
  //   3. valid timestamp in basename (`<origin>_<valid>_...`), else mtime
  std::optional<NFmiMetTime> vt;
  if (auto it = meta.find("Observation time"); it != meta.end())
    vt = parseUtcStamp(it->second.value);
  if (!vt)
    vt = parseUtcStamp(metaItem({"ForecastTimestamp"}));
  itsValidTime = vt ? *vt : parseTimeFromName(filename);

  // Forecast reference (origin) time, when the producer records it
  // separately from the valid time (ODIM `Timestamp`, or the first of two
  // leading filename stamps). Otherwise originTime() reports the valid time.
  if (auto ot = originTimeOf(metaItem({"Timestamp"}), filename))
  {
    itsOriginTime = *ot;
    itsHasOriginTime = true;
  }

  itsLabel = extractLabel(filename);

  // Param naming: prefer the "Quantity" attribute (human-readable, with
  // an explicit unit), then the ODIM quantity, fall back to filename label,
  // fall back to "Value".
  std::string odimQuantity = metaItem({"dataset1_data1_what_quantity", "what_quantity"});
  resolveParamNaming(meta, odimQuantity, itsLabel, itsParamName, itsParamUnits, itsParamId);

  // Gain / offset / nodata / undetect.
  readValueScaling(
      ds, meta, itsGain, itsOffset, itsNodata, itsHasNodata, itsUndetect, itsHasUndetect);

  // Optional descriptive fields for the metadata popup.
  if (auto it = meta.find("Temporal type"); it != meta.end())
    itsTemporalType = it->second.value;
  if (auto it = meta.find("Accumulation time"); it != meta.end())
    itsAccumulation = it->second.value + (it->second.unit.empty() ? "" : " " + it->second.unit);

  GDALRasterBand* band = ds->GetRasterBand(1);
  if (!band) throw std::runtime_error("no raster band: " + filename);

  std::vector<float> raw(itsNx * itsNy);
  CPLErr err = band->RasterIO(GF_Read, 0, 0, static_cast<int>(itsNx), static_cast<int>(itsNy),
                              raw.data(), static_cast<int>(itsNx), static_cast<int>(itsNy),
                              GDT_Float32, 0, 0);
  if (err != CE_None)
    throw std::runtime_error("RasterIO failed: " + filename + ": " + CPLGetLastErrorMsg());

  itsValues = scaledValues(raw, itsGain, itsOffset, itsHasNodata, itsNodata, itsHasUndetect, itsUndetect);
}

GdalRasterSource::~GdalRasterSource() = default;

std::vector<int> GdalRasterSource::paramIds() const
{
  return {itsParamId == 0 ? 1 : itsParamId};
}
std::string GdalRasterSource::paramShortName(int /*paramId*/) const { return itsParamName; }
std::string GdalRasterSource::paramLongName(int paramId) const { return paramShortName(paramId); }
std::string GdalRasterSource::paramUnits(int /*paramId*/) const { return itsParamUnits; }
int GdalRasterSource::currentParamId() const { return itsParamId == 0 ? 1 : itsParamId; }
bool GdalRasterSource::selectParamId(int paramId) { return paramId == currentParamId(); }

std::size_t GdalRasterSource::timeCount() const { return 1; }
std::size_t GdalRasterSource::currentTimeIndex() const { return 0; }
void GdalRasterSource::selectTimeIndex(std::size_t /*i*/) {}
NFmiMetTime GdalRasterSource::currentValidTime() const { return itsValidTime; }
NFmiMetTime GdalRasterSource::originTime() const
{
  return itsHasOriginTime ? itsOriginTime : itsValidTime;
}

std::size_t GdalRasterSource::levelCount() const { return 1; }
std::size_t GdalRasterSource::currentLevelIndex() const { return 0; }
void GdalRasterSource::selectLevelIndex(std::size_t /*i*/) {}
float GdalRasterSource::levelValueAt(std::size_t /*i*/) const { return 0; }

float GdalRasterSource::interpolatedValue(double lat, double lon) const
{
  if (!itsArea || itsValues.empty())
    return std::numeric_limits<float>::quiet_NaN();
  const NFmiPoint world = itsArea->LatLonToWorldXY(NFmiPoint(lon, lat));
  if (itsPixelW == 0 || itsPixelH == 0)
    return std::numeric_limits<float>::quiet_NaN();
  const double col = (world.X() - itsOriginX) / itsPixelW;
  const double row = (world.Y() - itsOriginY) / itsPixelH;
  if (col < 0 || row < 0 || col >= static_cast<double>(itsNx) ||
      row >= static_cast<double>(itsNy))
    return std::numeric_limits<float>::quiet_NaN();
  const auto i = static_cast<std::size_t>(col);
  const auto j = static_cast<std::size_t>(row);
  return itsValues[j * itsNx + i];
}

void GdalRasterSource::uvToLatLon(double u, double v, double& lat, double& lon) const
{
  if (!itsArea)
  {
    DataSource::uvToLatLon(u, v, lat, lon);
    return;
  }
  // Suppress GDAL/PROJ stderr from points sampled outside the projection's
  // valid range during viewport/coastline math. We want to silently treat
  // those as out-of-grid rather than spam ERROR messages.
  CPLPushErrorHandler(CPLQuietErrorHandler);
  const NFmiPoint xy(u * itsArea->Width(), v * itsArea->Height());
  const NFmiPoint world = itsArea->XYToWorldXY(xy);
  const NFmiPoint ll = itsArea->WorldXYToLatLon(world);
  CPLPopErrorHandler();
  lat = ll.Y();
  lon = ll.X();
}

void GdalRasterSource::latLonToUV(double lat, double lon, double& u, double& v) const
{
  if (!itsArea)
  {
    DataSource::latLonToUV(lat, lon, u, v);
    return;
  }
  CPLPushErrorHandler(CPLQuietErrorHandler);
  const NFmiPoint world = itsArea->LatLonToWorldXY(NFmiPoint(lon, lat));
  const NFmiPoint xy = itsArea->WorldXYToXY(world);
  CPLPopErrorHandler();
  const double w = itsArea->Width();
  const double h = itsArea->Height();
  u = w > 0 ? xy.X() / w : 0.0;
  v = h > 0 ? xy.Y() / h : 0.0;
}

LatLonBox GdalRasterSource::boundingBox() const
{
  LatLonBox b;
  if (!itsArea) return b;
  b.minLat = std::numeric_limits<double>::infinity();
  b.maxLat = -std::numeric_limits<double>::infinity();
  b.minLon = std::numeric_limits<double>::infinity();
  b.maxLon = -std::numeric_limits<double>::infinity();
  const double w = itsArea->Width();
  const double h = itsArea->Height();
  // Edge sampling can land outside the projection's valid latitude range
  // (e.g. EPSG:3067 / TM35FIN sweeps a corner that PROJ rejects). Push a
  // quiet error handler around the whole loop instead of having PROJ spam
  // stderr for each rejected point.
  CPLPushErrorHandler(CPLQuietErrorHandler);
  auto add = [&](double x, double y) {
    NFmiPoint world = itsArea->XYToWorldXY(NFmiPoint(x, y));
    NFmiPoint ll = itsArea->WorldXYToLatLon(world);
    b.minLat = std::min(b.minLat, ll.Y());
    b.maxLat = std::max(b.maxLat, ll.Y());
    b.minLon = std::min(b.minLon, ll.X());
    b.maxLon = std::max(b.maxLon, ll.X());
  };
  constexpr int kSamples = 60;
  for (int i = 0; i <= kSamples; ++i)
  {
    const double t = static_cast<double>(i) / kSamples;
    add(0, t * h);
    add(w, t * h);
    add(t * w, 0);
    add(t * w, h);
  }
  CPLPopErrorHandler();
  return b;
}

std::vector<std::pair<std::string, std::string>> GdalRasterSource::extraMetadata() const
{
  std::vector<std::pair<std::string, std::string>> rows;
  rows.emplace_back("Format", itsFormat);
  rows.emplace_back("Grid size", std::to_string(itsNx) + "x" + std::to_string(itsNy));
  if (!itsLabel.empty()) rows.emplace_back("Label", itsLabel);
  if (!itsParamUnits.empty()) rows.emplace_back("Unit", itsParamUnits);
  if (!itsAccumulation.empty()) rows.emplace_back("Accumulation", itsAccumulation);
  if (!itsTemporalType.empty()) rows.emplace_back("Temporal type", itsTemporalType);
  rows.emplace_back("Gain", std::to_string(itsGain));
  rows.emplace_back("Offset", std::to_string(itsOffset));
  if (itsHasNodata) rows.emplace_back("Nodata", std::to_string(itsNodata));
  if (itsHasUndetect) rows.emplace_back("Undetect", std::to_string(itsUndetect));
  if (!itsWkt.empty())
  {
    auto pos = itsWkt.find("PROJCS[\"");
    if (pos != std::string::npos)
    {
      auto end = itsWkt.find('"', pos + 8);
      if (end != std::string::npos)
        rows.emplace_back("Projection", itsWkt.substr(pos + 8, end - pos - 8));
    }
  }
  return rows;
}

std::string GdalRasterSource::gridSignature() const
{
  // WKT, dimensions, and the GeoTransform together pin down the grid:
  // two files only match when their projection and pixel grid agree
  // bit-for-bit. Within one producer's output that's a strict yes/no.
  char gt[160];
  std::snprintf(gt, sizeof(gt), "%g,%g,%g,%g", itsOriginX, itsOriginY, itsPixelW, itsPixelH);
  return std::string("tif:") + itsWkt + "|" + std::to_string(itsNx) + "x" +
         std::to_string(itsNy) + "|" + gt;
}
}  // namespace Qdless
