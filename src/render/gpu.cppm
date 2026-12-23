module;
#include <cstdint>

#include <EASTL/array.h>
#include <EASTL/fixed_vector.h>
#include <EASTL/span.h>
#include <EASTL/tuple.h>
#include <EASTL/type_traits.h>
#include <EASTL/unique_ptr.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

/**
 * SDL_GPU device, swapchain + depth target, and SoA storage-buffer instanced
 * renderer.
 */
export module gpu;
import aliases;
import components;
import debug;
import generics;
import thread_pool;
import window;

export namespace render {

  /// Initial configuration options passed to `GpuDevice::create`.
  struct GpuConfig {
    bool debug_mode = true;
    bool vsync = false;
  };

  /// Uniform buffer payload matching the vertex shader camera layout.
  struct CameraData {
    eastl::array<float, 16> view_proj{}; // Column-major 4x4 matrix
    eastl::array<float, 3> right{1.0f, 0.0f, 0.0f};
    float pad0 = 0.0f;
    eastl::array<float, 3> up{0.0f, 1.0f, 0.0f};
    float pad1 = 0.0f;
  };

  /// Constructs a `CameraData` uniform block from world-space camera vectors.
  [[nodiscard]] inline CameraData make_camera(
    glm::vec3 eye,
    glm::vec3 target,
    glm::vec3 world_up,
    float fov_degrees,
    float aspect,
    float near_plane,
    float far_plane
  ) noexcept {
    glm::mat4 view = glm::lookAt(eye, target, world_up);
    glm::mat4 proj = glm::perspective(
      glm::radians(fov_degrees),
      aspect,
      near_plane,
      far_plane
    );
    glm::mat4 view_proj = proj * view;

    // Camera basis vectors in world space for billboard quad expansion
    glm::vec3 forward = glm::normalize(target - eye);
    glm::vec3 right = glm::normalize(glm::cross(forward, world_up));
    glm::vec3 up = glm::cross(right, forward);

    CameraData cam{};
    const float* vp_ptr = glm::value_ptr(view_proj);
    for (usize i = 0; i < 16; ++i) {
      cam.view_proj[i] = vp_ptr[i];
    }
    cam.right = {right.x, right.y, right.z};
    cam.up = {up.x, up.y, up.z};
    return cam;
  }

  /**
   * Non-owning view over an archetype's contiguous SoA transform and radius
   * columns.
   */
  struct RenderSpan {
    const float* px = nullptr;
    const float* py = nullptr;
    const float* pz = nullptr;
    const float* radius = nullptr;
    uint32_t count = 0;
  };

  /// Concept satisfied by archetypes with `Position` and `BoundingSphere`.
  template <typename Arch>
  concept RenderableArchetype =
    gen::ContainsAll<
      typename Arch::Components,
      ecs::Position,
      ecs::BoundingSphere
    >;

  /// Concept satisfied by ECS worlds exposing `archetypes()`.
  template <typename WorldType>
  concept RenderableWorld = requires(WorldType& w) {
    w.archetypes();
  };

  /// RAII NVI `SDL_GPU` device and instanced SoA sphere renderer interface.
  class GpuDevice {
  public:
    static constexpr uint32_t INITIAL_CAPACITY = 300'000;

    GpuDevice() = default;
    GpuDevice(const GpuDevice&) = delete;
    GpuDevice& operator=(const GpuDevice&) = delete;
    virtual ~GpuDevice() = default;

    /// Creates an owned GPU device bound to `window` and `thread_pool`.
    [[nodiscard]] static eastl::unique_ptr<GpuDevice> create(
      platform::Window& window,
      core::ThreadPool& thread_pool,
      debug::Logger& logger,
      const GpuConfig& cfg = {}
    );

    /// Returns true if the underlying `SDL_GPUDevice` initialized cleanly.
    [[nodiscard]] bool is_valid() const noexcept {
      return do_is_valid();
    }

    /// Returns the active GPU driver name (e.g., `"vulkan"`, `"direct3d12"`).
    [[nodiscard]] const char* backend_name() const noexcept {
      return do_backend_name();
    }

    /**
     * Streams all `spans` into SoA GPU storage buffers via a single cycled
     * transfer buffer and renders all instances in one draw call.
     */
    void render_spheres(
      eastl::span<const RenderSpan> spans,
      const CameraData& camera,
      float clear_r = 0.06f,
      float clear_g = 0.07f,
      float clear_b = 0.10f
    ) noexcept {
      do_render_spheres(spans, camera, clear_r, clear_g, clear_b);
    }

  private:
    virtual bool do_is_valid() const noexcept = 0;
    virtual const char* do_backend_name() const noexcept = 0;
    virtual void do_render_spheres(
      eastl::span<const RenderSpan> spans,
      const CameraData& camera,
      float clear_r,
      float clear_g,
      float clear_b
    ) noexcept = 0;
  };

  /// Extracts all archetypes with `Position` + `BoundingSphere` and renders them.
  template <RenderableWorld WorldType>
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
        using Arch = eastl::decay_t<decltype(arch)>;
        if constexpr (
          RenderableArchetype<Arch> &&
          !gen::InList<ecs::CameraLook, typename Arch::Components>
        ) {
          if (arch.count > 0) {
            auto [px, py, pz] = arch.template get_row<ecs::Position>().span();
            auto [pr] = arch.template get_row<ecs::BoundingSphere>().span();
            spans.push_back(RenderSpan{
              px,
              py,
              pz,
              reinterpret_cast<const float*>(pr),
              static_cast<uint32_t>(arch.count)
            });
          }
        }
      };
      (collect(archs), ...);
    }, world.archetypes());

    gpu.render_spheres(spans, camera, clear_r, clear_g, clear_b);
  }

} // export namespace render
