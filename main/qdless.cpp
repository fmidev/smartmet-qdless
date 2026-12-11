// qdless: an interactive UTF-8 viewer for SmartMet querydata files.
//
// Step 2 skeleton: opens a .sqd file, samples the first parameter / first
// time / first level into a quadrant-block raster and dumps one frame to
// stdout. Future steps add the ncurses event loop, panels, animation,
// coastline overlay and mouse-driven probe/timeseries.

#include "QdlessApp.h"
#include "QdlessCatalog.h"
#include "QdlessExitEffect.h"

#include <boost/program_options.hpp>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <typeinfo>
#include <unistd.h>
#include <array>
#include <cctype>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace po = boost::program_options;

namespace
{
// Print the exit effect names grouped by theme
void listExitEffects()
{
  std::cout << "Exit effects (use names with --exit-effect):\n";
  const int nThemes = Qdless::exitThemeCount();
  for (int t = 0; t < nThemes; ++t)
  {
    const std::vector<int> members = Qdless::exitEffectsInTheme(t);
    if (members.empty())
      continue;
    std::cout << "\n  " << Qdless::exitThemeName(t) << ":\n";
    for (int i : members)
      std::cout << "    " << Qdless::exitEffectName(i) << '\n';
  }
}

// --dir auto-detects tree mode: when the argument has subdirectories
// but no image files directly in it, treat it as the root of a PNG
// tree and hand it to App for the picker. Otherwise add its files to
// the positional inputs.
void resolveDirArgument(const std::string& dirArg,
                        Qdless::Options& opts,
                        std::vector<std::string>& positional)
{
  static const std::array<std::string_view, 4> kImgExts = {".png", ".webp", ".jpg",
                                                           ".jpeg"};
  auto isImageExt = [&](const std::filesystem::path& p) {
    if (!p.has_extension()) return false;
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    for (auto e : kImgExts)
      if (ext == e) return true;
    return false;
  };
  std::error_code ec;
  bool anyImageFile = false;
  bool anySubdir = false;
  std::vector<std::string> rootFiles;
  for (const auto& entry : std::filesystem::directory_iterator(dirArg, ec))
  {
    if (entry.is_regular_file())
    {
      rootFiles.push_back(entry.path().string());
      if (isImageExt(entry.path())) anyImageFile = true;
    }
    else if (entry.is_directory())
    {
      anySubdir = true;
    }
  }
  if (!anyImageFile && anySubdir)
  {
    // Tree mode — defer the file list to the App's picker.
    opts.browseRoot = dirArg;
  }
  else
  {
    // Flat mode: today's behaviour. Include every regular file so
    // non-image batches (a directory of .sqd files, etc.) still
    // work.
    for (auto& f : rootFiles) positional.push_back(std::move(f));
    std::sort(positional.begin(), positional.end());
  }
}

// Split -p on commas. Trim whitespace; drop empty entries.
std::vector<std::string> splitParameterList(const std::string& paramArg)
{
  std::vector<std::string> out;
  std::size_t start = 0;
  while (start <= paramArg.size())
  {
    const std::size_t comma = paramArg.find(',', start);
    const std::size_t end = (comma == std::string::npos) ? paramArg.size() : comma;
    std::size_t lo = start;
    std::size_t hi = end;
    while (lo < hi && std::isspace(static_cast<unsigned char>(paramArg[lo]))) ++lo;
    while (hi > lo && std::isspace(static_cast<unsigned char>(paramArg[hi - 1]))) --hi;
    if (hi > lo) out.emplace_back(paramArg.substr(lo, hi - lo));
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return out;
}
}  // namespace

// -X: re-run this qdless (minus -X) inside the qdless-gui window. Only
// returns on error.
static int execGuiWindow(int argc, char* argv[], const po::variables_map& vm)
{
  for (const char* other : {"dump", "extrema", "list-exit-effects", "help"})
  {
    // bool_switch options are always present in the map; they count when true
    const bool given = vm.count(other) != 0U && (vm[other].value().type() != typeid(bool) ||
                                                 vm[other].as<bool>());
    if (given)
    {
      std::cerr << "qdless: -X cannot be combined with --" << other << '\n';
      return 1;
    }
  }
  const char* x11 = std::getenv("DISPLAY");
  const char* wayland = std::getenv("WAYLAND_DISPLAY");
  if ((x11 == nullptr || *x11 == '\0') && (wayland == nullptr || *wayland == '\0'))
  {
    std::cerr << "qdless: -X needs a graphical display\n";
    return 1;
  }

  std::error_code ec;
  const std::string self = std::filesystem::read_symlink("/proc/self/exe", ec).string();
  std::vector<std::string> args = {"qdless-gui", "--", ec ? std::string(argv[0]) : self};
  for (int i = 1; i < argc; ++i)
  {
    const std::string_view a = argv[i];
    if (a != "-X" && a != "--x11")
      args.emplace_back(argv[i]);
  }
  std::vector<char*> cargs;
  cargs.reserve(args.size() + 1);
  for (auto& a : args)
    cargs.push_back(a.data());
  cargs.push_back(nullptr);
  ::execvp(cargs[0], cargs.data());
  if (errno == ENOENT)
    std::cerr << "qdless: -X needs the smartmet-qdless-gui package\n";
  else
    std::cerr << "qdless: cannot run qdless-gui: " << std::strerror(errno) << '\n';
  return 1;
}

int main(int argc, char* argv[])
{
  try
  {
    Qdless::Options opts;
    std::string paramArg;
    std::string dirArg;
    std::vector<std::string> positional;
    po::options_description desc("qdless options");
    desc.add_options()                                                                 //
        ("help,h", "show this help message")                                           //
        ("param,p", po::value<std::string>(&paramArg),
         "parameter name; comma-separated for multi-panel (e.g. -p T,RH,P)")           //
        ("layout",
         po::value<std::string>(&opts.layoutOverride),
         "panel layout: single, side, or quad (default: derived from -p)")             //
        ("time,t",
         po::value<int>(&opts.timeIndex)->default_value(0),
         "time index (0-based; -1 = last)")                                            //
        ("level,l",
         po::value<int>(&opts.levelIndex)->default_value(0),
         "level index (0-based; -1 = last)")                                           //
        ("palette",
         po::value<std::string>(&opts.paletteOverride),
         "palette name (overrides config lookup)")                                     //
        ("palette-dir",
         po::value<std::string>(&opts.paletteDir)->default_value(opts.paletteDir),
         "directory of palette JSON files")                                            //
        ("config,c",
         po::value<std::string>(&opts.configFile)->default_value(opts.configFile),
         "qdless.conf path")                                                           //
        ("coastline-dir",
         po::value<std::string>(&opts.coastlineDir)->default_value(opts.coastlineDir),
         "directory of gshhg-gmt-nc4 binned NetCDF files")                             //
        ("no-coastline", po::bool_switch(&opts.noCoastline), "disable coastline overlay") //
        ("no-borders", po::bool_switch(&opts.noBorders), "disable political-border overlay") //
        ("min-lake-area",
         po::value<double>(&opts.minLakeAreaKm2)->default_value(opts.minLakeAreaKm2),
         "minimum lake area in km² to render (continents/islands always shown)") //
        ("min-lake-roundness",
         po::value<double>(&opts.minLakeRoundness)->default_value(opts.minLakeRoundness),
         "minimum compactness 4πA/L² for lakes (1=circle, drops fractal lakes)") //
        ("min-island-area",
         po::value<double>(&opts.minIslandAreaKm2)->default_value(opts.minIslandAreaKm2),
         "minimum island area in km² (continents always shown; 0 disables)") //
        ("dump", po::bool_switch(&opts.dumpAndExit), "render one frame to stdout and exit") //
        ("x11,X", "open a graphical window (qdless-gui) instead of using the terminal; "
                  "maps are drawn at full screen resolution") //
        ("no-exit-effect", po::bool_switch(&opts.noExitEffect),
         "disable the random animation played when quitting") //
        ("exit-message", po::value<std::string>(&opts.exitMessage),
         "text for the word-reveal exit effect (A-Z and spaces); "
         "default: a random famous closing line") //
        ("exit-effect", po::value<std::string>(&opts.exitEffects),
         "pin the quit animation to a named effect, or a comma-separated set "
         "to pick from at random (see --list-exit-effects); default: any") //
        ("list-exit-effects", "list the exit effect names and exit") //
        ("3d", po::bool_switch(&opts.start3D),
         "start in 3D point-cloud mode (PVOL or multi-level QueryData with height field)") //
        ("globe", po::bool_switch(&opts.startGlobe),
         "start in globe view (orthographic 3D sphere; any gridded geographic source)") //
        ("globe-surface", po::value<std::string>(&opts.globeSurface),
         "initial globe surface fill: outline|ocean|land|both (cycle live with 'o')") //
        ("sun", po::bool_switch(&opts.showSunlight),
         "shadow the unlit side of the Earth: civil / nautical / astronomical "
         "twilight and night (toggle live with 'u')") //
        ("extrema", po::bool_switch(&opts.dumpExtrema),
         "print persistent 3D local maxima/minima (per-level-median anomaly) and exit") //
        ("dir",
         po::value<std::string>(&dirArg),
         "directory whose files (sorted by filename) form the time series") //
        ("catalog",
         po::value<std::string>(&opts.catalogRoot)->implicit_value(""),
         "root of a SmartMet/radon \"masala\" file store to browse "
         "(producer/reftime/geometry); or a cube directory to open directly. "
         "Given with no path, discovers weather-data mounts from fstab and lets "
         "you pick one") //
        ("pg",
         po::value<std::string>(&opts.pgConn),
         "PostgreSQL/PostGIS connection string (libpq DSN), e.g. "
         "\"host=foo dbname=bar user=baz\"") //
        ("schema",
         po::value<std::string>(&opts.pgSchema),
         "PostGIS schema to filter the layer picker to") //
        ("table",
         po::value<std::string>(&opts.pgTable),
         "PostGIS table (schema.name) — skip the layer picker and open "
         "this table directly") //
        ("file", po::value<std::vector<std::string>>(&positional),
         "input file(s); pass multiple for a multi-time series");

    po::positional_options_description pos;
    pos.add("file", -1);

    po::variables_map vm;
    po::store(po::command_line_parser(argc, argv).options(desc).positional(pos).run(), vm);
    po::notify(vm);

    if (vm.count("x11") != 0U)
      return execGuiWindow(argc, argv, vm);

    // A bare `--catalog` (no path) means "discover weather-data mounts from
    // fstab and present a picker" — distinct from --catalog not being given.
    if (vm.count("catalog") != 0U && opts.catalogRoot.empty())
      opts.catalogDiscover = true;

    if (vm.count("list-exit-effects") != 0U)
    {
      // Grouped by theme (Cinema, History, Maths & physics, ...) so the
      // ~200-strong roster is browsable. Within a theme effects stay in
      // their alphabetical kNames[] order. Names remain the canonical
      // identifier for --exit-effect (theme is purely a display detail).
      listExitEffects();
      return 0;
    }

    // Resolve inputs: positionals + --dir contents. Multiple files build a
    // MultiFileSource; one file goes through the single-file fast path.
    // --dir auto-detects tree mode: when the argument has subdirectories
    // but no image files directly in it, treat it as the root of a PNG
    // tree and hand it to App for the picker. Otherwise use today's flat
    // behaviour. Image-extension heuristic ignores stray dotfiles like
    // .DS_Store / .placeholder.
    if (!dirArg.empty())
    {
      resolveDirArgument(dirArg, opts, positional);
    }
    if (positional.size() == 1) opts.filename = positional.front();
    else if (positional.size() > 1) opts.filenames = std::move(positional);

    if (vm.count("help") != 0U ||
        (opts.filename.empty() && opts.filenames.empty() && opts.pgConn.empty() &&
         opts.browseRoot.empty() && opts.catalogRoot.empty() && !opts.catalogDiscover))
    {
      std::cout << "Usage: qdless [options] <file> [<file> ...]\n"
                << "       qdless [options] --dir <directory>\n"
                << "       qdless [options] --pg \"<dsn>\" "
                   "[--schema <name>] [--table schema.name]\n\n"
                << "  --dir argument is treated as a flat animation directory\n"
                << "  when it contains files directly, otherwise as the root\n"
                << "  of a PNG tree to browse.\n\n"
                << desc << '\n';
      return vm.count("help") != 0U ? 0 : 1;
    }

    // Split -p on commas. Trim whitespace; drop empty entries.
    if (!paramArg.empty())
    {
      const auto names = splitParameterList(paramArg);
      opts.parameterOverrides.insert(opts.parameterOverrides.end(), names.begin(), names.end());
    }

    // Bare `--catalog`: fail early (before ncurses) with a clear message if no
    // weather-data mounts are discoverable, rather than flashing the curses UI.
    if (opts.catalogDiscover && Qdless::MasalaCatalog::discoverWeatherRoots().empty())
    {
      std::cerr << "qdless: no weather-data mounts found in "
                << Qdless::MasalaCatalog::fstabPath()
                << " (looked for s3fs / NFS mounts under /masala or matching known models)\n";
      return 1;
    }

    // --extrema is a one-shot text report; treat it like --dump (no curses).
    bool dump = opts.dumpAndExit || opts.dumpExtrema;
    Qdless::App app(std::move(opts));
    return dump ? app.runOnce() : app.runInteractive();
  }
  catch (const std::exception& e)
  {
    std::cerr << "qdless: " << e.what() << '\n';
    return 1;
  }
}
