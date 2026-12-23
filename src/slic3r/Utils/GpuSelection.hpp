#ifndef slic3r_GpuSelection_hpp_
#define slic3r_GpuSelection_hpp_

#include <string>
#include <vector>

// Which processor draws the 3D views. The plater draws with OpenGL, the web pages with WebView2; on a computer with a
// graphics card both are to use it, the fastest one when there are several, and the program says when they do not.
namespace Slic3r::GpuSelection {

// The graphics cards of the computer, by name; empty without one (or off Windows).
std::vector<std::string> hardware_gpus();

// Before any window: asks WebView2 for the high-performance card, and on a computer with more than one card sets this
// program to the high-performance one in the Windows graphics settings, unless the person already chose there.
void prefer_high_performance_gpu();

// Whether an OpenGL renderer name is a software one (the processor drawing).
bool is_software_renderer(const std::string& renderer);

} // namespace Slic3r::GpuSelection

#endif // slic3r_GpuSelection_hpp_
