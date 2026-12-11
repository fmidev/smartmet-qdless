// Placeholder until the GTK window mode lands (plan Task 7)
#include <iostream>
#include <string>
#include <vector>

namespace QdlessGui
{
int runWindow(const std::vector<std::string>&, const std::string&, int, int)
{
  std::cerr << "qdless-gui: window mode is not implemented yet; use --snapshot\n";
  return 2;
}
}  // namespace QdlessGui
