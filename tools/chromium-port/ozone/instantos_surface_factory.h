// Frames for InstantOS windows: software compositing draws into a canvas whose
// damaged area goes into the window's shared-memory surface; GPU compositing
// draws with ANGLE (on Vulkan: the GPU's driver or SwiftShader) into a pbuffer
// read back into that surface at every swap; native EGL (Mesa,
// --use-gl=egl) hands the GPU's buffers to the compositor as they are. All
// draw through an InstantOSDrawingTarget, so the display compositor runs in
// the GPU process (or, with --in-process-gpu, in the browser).

#ifndef UI_OZONE_PLATFORM_INSTANTOS_INSTANTOS_SURFACE_FACTORY_H_
#define UI_OZONE_PLATFORM_INSTANTOS_INSTANTOS_SURFACE_FACTORY_H_

#include <memory>
#include <vector>

#include "ui/ozone/public/surface_factory_ozone.h"

namespace ui {

class InstantOSSurfaceFactory : public SurfaceFactoryOzone {
 public:
  InstantOSSurfaceFactory();
  InstantOSSurfaceFactory(const InstantOSSurfaceFactory&) = delete;
  InstantOSSurfaceFactory& operator=(const InstantOSSurfaceFactory&) = delete;
  ~InstantOSSurfaceFactory() override;

  // SurfaceFactoryOzone:
  std::vector<gl::GLImplementationParts> GetAllowedGLImplementations() override;
  GLOzone* GetGLOzone(const gl::GLImplementationParts& implementation) override;
  std::unique_ptr<SurfaceOzoneCanvas> CreateCanvasForWidget(
      gfx::AcceleratedWidget widget) override;

 private:
  std::unique_ptr<GLOzone> egl_;          // ANGLE, frames read back
  std::unique_ptr<GLOzone> native_egl_;   // Mesa's EGL, frames as dma-bufs
};

}  // namespace ui

#endif  // UI_OZONE_PLATFORM_INSTANTOS_INSTANTOS_SURFACE_FACTORY_H_
