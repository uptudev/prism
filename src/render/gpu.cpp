module;
#include "glm/ext/vector_float3.hpp"
#include <array>
#include <cstdint>
#include <span>

#include <EASTL/fixed_vector.h>
#include <EASTL/utility.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

/**
 * SDL_GPU device, swapchain + depth target, and SoA storage-buffer instanced renderer.
 */
export module gpu;
import aliases;
import generics;
import components;
import window;

export namespace render {

  struct GpuConfig {
    bool debug_mode = true;
    bool vsync = false;
  };

  struct CameraData {
    std::array<float, 16> view_proj{}; // Column-major 4x4 matrix
    std::array<float, 3> right{1.0f, 0.0f, 0.0f};
    float _pad0 = 0.0f;
    std::array<float, 3> up{0.0f, 1.0f, 0.0f};
    float _pad1 = 0.0f;
  };

  CameraData make_camera(
    glm::vec3 eye,
    glm::vec3 target,
    glm::vec3 world_up,
    float fov_degrees,
    float aspect,
    float near_plane,
    float far_plane
  ) {
    glm::mat4 view = glm::lookAt(eye, target, world_up);
    glm::mat4 proj = glm::perspective(glm::radians(fov_degrees), aspect, near_plane, far_plane);

    // Note: If using Vulkan backend and Y appears inverted, uncomment:
    // proj[1][1] *= -1.0f;

    glm::mat4 view_proj = proj * view;

    // Camera basis vectors in world space (for billboard quad expansion in vertex shader)
    glm::vec3 forward = glm::normalize(target - eye);
    glm::vec3 right = glm::normalize(glm::cross(forward, world_up));
    glm::vec3 up = glm::cross(right, forward);

    render::CameraData cam{};
    std::memcpy(cam.view_proj.data(), glm::value_ptr(view_proj), sizeof(float) * 16);
    cam.right = {right.x, right.y, right.z};
    cam.up = {up.x, up.y, up.z};
    return cam;
  }

  /** Non-owning view over an archetype's contiguous SoA transform/radius columns. */
  struct RenderSpan {
    const float* px = nullptr;
    const float* py = nullptr;
    const float* pz = nullptr;
    const float* radius = nullptr;
    uint32_t count = 0;
  };

  class GpuDevice {
  public:
    static constexpr uint32_t kInitialCapacity = 300'000;

  GpuDevice(platform::Window& window, const GpuConfig& cfg = {});
  ~GpuDevice();

  GpuDevice(const GpuDevice&) = delete;
  GpuDevice& operator=(const GpuDevice&) = delete;
  GpuDevice(GpuDevice&& other) noexcept;
  GpuDevice& operator=(GpuDevice&& other) noexcept;

  [[nodiscard]] bool is_valid() const noexcept { return device_ != nullptr; }
  [[nodiscard]] const char* backend_name() const noexcept;

  /**
   * Streams all `spans` into SoA GPU storage buffers via a single cycled transfer
   * buffer and renders all instances in one `SDL_DrawGPUPrimitives` call.
   */
  void render_spheres(
                      std::span<const RenderSpan> spans,
                      const CameraData& camera,
                      float clear_r = 0.06f,
                      float clear_g = 0.07f,
                      float clear_b = 0.10f
                     ) noexcept;

  private:
    bool create_pipeline() noexcept;
    bool ensure_buffers(uint32_t instance_capacity) noexcept;
    void ensure_depth_texture(uint32_t width, uint32_t height) noexcept;
    void destroy() noexcept;

  void* device_ = nullptr;         // SDL_GPUDevice*
  void* window_ = nullptr;         // SDL_Window*
  void* pipeline_ = nullptr;       // SDL_GPUGraphicsPipeline*
  void* transfer_buf_ = nullptr;   // SDL_GPUTransferBuffer*
  void* depth_tex_ = nullptr;      // SDL_GPUTexture*
  std::array<void*, 4> ssbo_{};    // SDL_GPUBuffer* for [px, py, pz, radius]
  uint32_t capacity_ = 0;
  uint32_t depth_w_ = 0;
  uint32_t depth_h_ = 0;
  };

  /** Extracts all archetypes with `Position` + `BoundingSphere` and renders them. */
  template <typename WorldType>
  void submit_world(
                    GpuDevice& gpu,
                    WorldType& world,
                    const CameraData& camera,
                    float clear_r = 0.06f,
                    float clear_g = 0.07f,
                    float clear_b = 0.10f
                   ) noexcept {
    eastl::fixed_vector<RenderSpan, 64, true> spans;
    eastl::apply([&](auto&... archs) {
      auto collect = [&](auto& arch) {
        using Arch = std::decay_t<decltype(arch)>;
        if constexpr (gen::HasAllComponents<typename Arch::Components, ecs::Position, ecs::BoundingSphere>) {
          if (arch.count > 0) {
            auto [px, py, pz] = arch.template get_row<ecs::Position>().span();
            auto [pr] = arch.template get_row<ecs::BoundingSphere>().span();
            spans.push_back(RenderSpan{
              px, py, pz, reinterpret_cast<const float*>(pr), static_cast<uint32_t>(arch.count)
            });
          }
        }
      };
      (collect(archs), ...);
    }, world.archetypes());

    gpu.render_spheres(spans, camera, clear_r, clear_g, clear_b);
  }

} // export namespace render
