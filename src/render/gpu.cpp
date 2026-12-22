module;
#include <EASTL/array.h>
#include <EASTL/fixed_vector.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL.h>
#include <tracy/Tracy.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <span>

module gpu;
import aliases;
import clock;
import debug;
import thread_pool;
import window;

namespace render {

  namespace {


    struct CopySliceTask {
      std::span<const RenderSpan> spans;
      const usize* span_offsets;
      float* dst_x;
      float* dst_y;
      float* dst_z;
      float* dst_r;
      usize begin_idx;
      usize end_idx;
      std::atomic<uint32_t>* remaining;

      void execute() const noexcept {
        ZoneScopedN("GpuDevice::upload_slice");
        for (usize i = 0; i < spans.size(); ++i) {
          const usize sp_start = span_offsets[i];
          const usize sp_end = sp_start + spans[i].count;

          // Intersect [sp_start, sp_end) with this task's [begin_idx, end_idx)
          const usize lo = std::max(sp_start, begin_idx);
          const usize hi = std::min(sp_end, end_idx);
          if (lo >= hi) continue;

          const usize local_off = lo - sp_start;
          const usize count = hi - lo;
          const usize bytes = count * sizeof(float);

          std::memcpy(dst_x + lo, spans[i].px + local_off, bytes);
          std::memcpy(dst_y + lo, spans[i].py + local_off, bytes);
          std::memcpy(dst_z + lo, spans[i].pz + local_off, bytes);
          std::memcpy(dst_r + lo, spans[i].radius + local_off, bytes);
        }
        remaining->fetch_sub(1, std::memory_order_release);
      }
    };

    void run_copy_slice_task(void* raw) {
      static_cast<CopySliceTask*>(raw)->execute();
    }

    SDL_GPUShader* load_shader(
      SDL_GPUDevice* dev,
      const char* base_path,
      SDL_GPUShaderStage stage,
      uint32_t num_storage_buffers,
      uint32_t num_uniform_buffers
    ) noexcept {
      SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(dev);
      SDL_GPUShaderFormat fmt = SDL_GPU_SHADERFORMAT_INVALID;
      const char* ext = nullptr;
      const char* entry = "main";

      if (supported & SDL_GPU_SHADERFORMAT_SPIRV) {
        fmt = SDL_GPU_SHADERFORMAT_SPIRV;
        ext = ".spv";
      } else if (supported & SDL_GPU_SHADERFORMAT_DXIL) {
        fmt = SDL_GPU_SHADERFORMAT_DXIL;
        ext = ".dxil";
      } else if (supported & SDL_GPU_SHADERFORMAT_MSL) {
        fmt = SDL_GPU_SHADERFORMAT_MSL;
        ext = ".msl";
        entry = "main0";
      } else {
        return nullptr;
      }

      const char* exe_dir = SDL_GetBasePath();
      if (!exe_dir) return nullptr;

      char path[512];
      SDL_snprintf(path, sizeof(path), "%s%s%s", exe_dir, base_path, ext);

      size_t code_size = 0;
      void* code = SDL_LoadFile(path, &code_size);
      if (!code) return nullptr;

      SDL_GPUShaderCreateInfo info{};
      info.code = static_cast<const Uint8*>(code);
      info.code_size = code_size;
      info.entrypoint = entry;
      info.format = fmt;
      info.stage = stage;
      info.num_storage_buffers = num_storage_buffers;
      info.num_uniform_buffers = num_uniform_buffers;

      SDL_GPUShader* shader = SDL_CreateGPUShader(dev, &info);
      SDL_free(code);
      return shader;
    }

  } // namespace

  GpuDevice::GpuDevice(platform::Window& window, const GpuConfig& cfg)
    : window_(window.native_handle()) {
    auto& logger = debug::Logger::init();

    if (!window_) {
      logger.critical("GpuDevice requires a valid platform::Window").flush();
      return;
    }

    SDL_GPUDevice* dev = SDL_CreateGPUDevice(
      SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL,
      cfg.debug_mode,
      nullptr
    );
    if (!dev) {
      logger.critical("SDL_CreateGPUDevice failed: {}", SDL_GetError()).flush();
      return;
    }

    auto* sdl_win = static_cast<SDL_Window*>(window_);
    if (!SDL_ClaimWindowForGPUDevice(dev, sdl_win)) {
      logger.critical("SDL_ClaimWindowForGPUDevice failed: {}", SDL_GetError()).flush();
      SDL_DestroyGPUDevice(dev);
      return;
    }

    if (!cfg.vsync) {
      SDL_SetGPUSwapchainParameters(
        dev, sdl_win, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_IMMEDIATE
      );
    }

    device_ = dev;

    if (!create_pipeline() || !ensure_buffers(kInitialCapacity)) {
      logger.critical("Failed to initialize SDL_GPU pipeline/buffers: {}", SDL_GetError()).flush();
      destroy();
      return;
    }

    logger.success("Initialized SDL_GPU backend: {}", SDL_GetGPUDeviceDriver(dev)).flush();
  }

  GpuDevice::~GpuDevice() {
    destroy();
  }

  void GpuDevice::destroy() noexcept {
    if (!device_) return;
    auto* dev = static_cast<SDL_GPUDevice*>(device_);

    if (depth_tex_) {
      SDL_ReleaseGPUTexture(dev, static_cast<SDL_GPUTexture*>(depth_tex_));
      depth_tex_ = nullptr;
    }
    if (transfer_buf_) {
      SDL_ReleaseGPUTransferBuffer(dev, static_cast<SDL_GPUTransferBuffer*>(transfer_buf_));
      transfer_buf_ = nullptr;
    }
    for (void*& buf : ssbo_) {
      if (buf) {
        SDL_ReleaseGPUBuffer(dev, static_cast<SDL_GPUBuffer*>(buf));
        buf = nullptr;
      }
    }
    if (pipeline_) {
      SDL_ReleaseGPUGraphicsPipeline(dev, static_cast<SDL_GPUGraphicsPipeline*>(pipeline_));
      pipeline_ = nullptr;
    }
    if (window_) {
      SDL_ReleaseWindowFromGPUDevice(dev, static_cast<SDL_Window*>(window_));
      window_ = nullptr;
    }
    SDL_DestroyGPUDevice(dev);
    device_ = nullptr;
    capacity_ = 0;
  }

  GpuDevice::GpuDevice(GpuDevice&& other) noexcept
    : device_(other.device_),
      window_(other.window_),
      pipeline_(other.pipeline_),
      transfer_buf_(other.transfer_buf_),
      depth_tex_(other.depth_tex_),
      ssbo_(other.ssbo_),
      capacity_(other.capacity_),
      depth_w_(other.depth_w_),
      depth_h_(other.depth_h_) {
    other.device_ = nullptr;
    other.window_ = nullptr;
    other.pipeline_ = nullptr;
    other.transfer_buf_ = nullptr;
    other.depth_tex_ = nullptr;
    other.ssbo_.fill(nullptr);
    other.capacity_ = 0;
  }

  GpuDevice& GpuDevice::operator=(GpuDevice&& other) noexcept {
    if (this != &other) {
      destroy();
      device_ = other.device_;
      window_ = other.window_;
      pipeline_ = other.pipeline_;
      transfer_buf_ = other.transfer_buf_;
      depth_tex_ = other.depth_tex_;
      ssbo_ = other.ssbo_;
      capacity_ = other.capacity_;
      depth_w_ = other.depth_w_;
      depth_h_ = other.depth_h_;

      other.device_ = nullptr;
      other.window_ = nullptr;
      other.pipeline_ = nullptr;
      other.transfer_buf_ = nullptr;
      other.depth_tex_ = nullptr;
      other.ssbo_.fill(nullptr);
      other.capacity_ = 0;
    }
    return *this;
  }

  const char* GpuDevice::backend_name() const noexcept {
    return device_ ? SDL_GetGPUDeviceDriver(static_cast<SDL_GPUDevice*>(device_)) : "None";
  }

  bool GpuDevice::create_pipeline() noexcept {
    auto* dev = static_cast<SDL_GPUDevice*>(device_);
    auto* win = static_cast<SDL_Window*>(window_);

    SDL_GPUShader* vs = load_shader(dev, "shaders/sphere.vert", SDL_GPU_SHADERSTAGE_VERTEX, 4, 1);
    SDL_GPUShader* fs = load_shader(dev, "shaders/sphere.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0);
    if (!vs || !fs) {
      if (vs) SDL_ReleaseGPUShader(dev, vs);
      if (fs) SDL_ReleaseGPUShader(dev, fs);
      return false;
    }

    SDL_GPUColorTargetDescription color_desc{};
    color_desc.format = SDL_GetGPUSwapchainTextureFormat(dev, win);

    SDL_GPUGraphicsPipelineCreateInfo pipe_info{};
    pipe_info.vertex_shader = vs;
    pipe_info.fragment_shader = fs;
    pipe_info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipe_info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipe_info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipe_info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    pipe_info.depth_stencil_state.enable_depth_test = true;
    pipe_info.depth_stencil_state.enable_depth_write = true;
    pipe_info.target_info.color_target_descriptions = &color_desc;
    pipe_info.target_info.num_color_targets = 1;
    pipe_info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D24_UNORM;
    pipe_info.target_info.has_depth_stencil_target = true;

    pipeline_ = SDL_CreateGPUGraphicsPipeline(dev, &pipe_info);

    SDL_ReleaseGPUShader(dev, vs);
    SDL_ReleaseGPUShader(dev, fs);
    return pipeline_ != nullptr;
  }

  bool GpuDevice::ensure_buffers(uint32_t instance_capacity) noexcept {
    if (instance_capacity <= capacity_) return true;

    auto* dev = static_cast<SDL_GPUDevice*>(device_);
    uint32_t new_cap = capacity_ > 0 ? capacity_ : kInitialCapacity;
    while (new_cap < instance_capacity) new_cap *= 2;

    if (transfer_buf_) {
      SDL_ReleaseGPUTransferBuffer(dev, static_cast<SDL_GPUTransferBuffer*>(transfer_buf_));
      transfer_buf_ = nullptr;
    }
    for (void*& buf : ssbo_) {
      if (buf) {
        SDL_ReleaseGPUBuffer(dev, static_cast<SDL_GPUBuffer*>(buf));
        buf = nullptr;
      }
    }

    const uint32_t col_bytes = new_cap * sizeof(float);

    // Single staging buffer holds all 4 SoA columns back-to-back
    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = col_bytes * 4;
    transfer_buf_ = SDL_CreateGPUTransferBuffer(dev, &tb_info);
    if (!transfer_buf_) return false;

    SDL_GPUBufferCreateInfo buf_info{};
    buf_info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    buf_info.size = col_bytes;

    for (usize i = 0; i < 4; ++i) {
      ssbo_[i] = SDL_CreateGPUBuffer(dev, &buf_info);
      if (!ssbo_[i]) return false;
    }

    capacity_ = new_cap;
    return true;
  }

  void GpuDevice::ensure_depth_texture(uint32_t width, uint32_t height) noexcept {
    if (depth_tex_ && depth_w_ == width && depth_h_ == height) return;

    auto* dev = static_cast<SDL_GPUDevice*>(device_);
    if (depth_tex_) {
      SDL_ReleaseGPUTexture(dev, static_cast<SDL_GPUTexture*>(depth_tex_));
      depth_tex_ = nullptr;
    }

    SDL_GPUTextureCreateInfo tex_info{};
    tex_info.type = SDL_GPU_TEXTURETYPE_2D;
    tex_info.format = SDL_GPU_TEXTUREFORMAT_D24_UNORM;
    tex_info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    tex_info.width = width;
    tex_info.height = height;
    tex_info.layer_count_or_depth = 1;
    tex_info.num_levels = 1;

    depth_tex_ = SDL_CreateGPUTexture(dev, &tex_info);
    depth_w_ = width;
    depth_h_ = height;
  }

  void GpuDevice::render_spheres(
    std::span<const RenderSpan> spans,
    const CameraData& camera,
    float clear_r,
    float clear_g,
    float clear_b
  ) noexcept {
    ZoneScopedN("GpuDevice::render_spheres");
    if (!device_ || !window_ || !pipeline_) return;

    uint32_t total_instances = 0;
    for (const auto& sp : spans) total_instances += sp.count;

    auto* dev = static_cast<SDL_GPUDevice*>(device_);
    auto* win = static_cast<SDL_Window*>(window_);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
    if (!cmd) return;

    // 1. Stream SoA columns directly into cycled transfer buffer -> SSBOs
    if (total_instances > 0 && ensure_buffers(total_instances)) {
      ZoneScopedN("GpuDevice::upload_soa");
      auto* tb = static_cast<SDL_GPUTransferBuffer*>(transfer_buf_);
      auto* mapped = static_cast<float*>(SDL_MapGPUTransferBuffer(dev, tb, true));

      if (mapped) {
        const usize stride = total_instances;
        float* dst_x = mapped + stride * 0;
        float* dst_y = mapped + stride * 1;
        float* dst_z = mapped + stride * 2;
        float* dst_r = mapped + stride * 3;

        // Precompute starting instance index for each RenderSpan
        eastl::fixed_vector<usize, 64, true> span_offsets;
        span_offsets.reserve(spans.size());
        usize cursor = 0;
        for (const auto& sp : spans) {
          span_offsets.push_back(cursor);
          cursor += sp.count;
        }

        // 65,536 instances = 1 MB across 4 float columns (keeps tasks coarse & cache-friendly)
        constexpr usize kChunkInstances = 65'536;
        constexpr usize kMaxSlices = 32;

        auto& pool = core::ThreadPool::init();
        const usize max_workers = std::min<usize>(pool.thread_count() + 1, kMaxSlices);
        const usize raw_slices = (stride + kChunkInstances - 1) / kChunkInstances;
        const usize num_slices = std::clamp<usize>(raw_slices, 1, max_workers);
        const usize slice_size = (stride + num_slices - 1) / num_slices;

        if (num_slices == 1) {
          std::atomic<uint32_t> dummy{1};
          CopySliceTask{
            spans, span_offsets.data(), dst_x, dst_y, dst_z, dst_r, 0, stride, &dummy
          }.execute();
        } else {
          eastl::array<CopySliceTask, kMaxSlices> tasks{};
          std::atomic<uint32_t> remaining{static_cast<uint32_t>(num_slices)};

          for (usize s = 0; s < num_slices; ++s) {
            const usize begin_idx = s * slice_size;
            const usize end_idx = std::min(begin_idx + slice_size, stride);
            tasks[s] = CopySliceTask{
              spans, span_offsets.data(), dst_x, dst_y, dst_z, dst_r, begin_idx, end_idx, &remaining
            };

            // Dispatch [0 .. num_slices - 2] to workers; run the final slice inline on main thread
            if (s + 1 < num_slices) {
              pool.submit(core::Job(&run_copy_slice_task, &tasks[s]));
            }
          }

          tasks[num_slices - 1].execute();

          while (remaining.load(std::memory_order_acquire) != 0) {
            core::cpu_pause();
          }
        }

        SDL_UnmapGPUTransferBuffer(dev, tb);
        SDL_GPUCopyPass* copy_pass = SDL_BeginGPUCopyPass(cmd);
        const uint32_t col_bytes = total_instances * sizeof(float);
        for (uint32_t i = 0; i < 4; ++i) {
          SDL_GPUTransferBufferLocation src{};
          src.transfer_buffer = tb;
          src.offset = i * col_bytes;
          SDL_GPUBufferRegion dst{};
          dst.buffer = static_cast<SDL_GPUBuffer*>(ssbo_[i]);
          dst.offset = 0;
          dst.size = col_bytes;
          SDL_UploadToGPUBuffer(copy_pass, &src, &dst, true);
        }
        SDL_EndGPUCopyPass(copy_pass);
      }
    }
    // 2. Acquire swapchain texture and execute instanced draw call
    SDL_GPUTexture* swapchain_tex = nullptr;
    uint32_t sw_w = 0, sw_h = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, win, &swapchain_tex, &sw_w, &sw_h)) {
      SDL_CancelGPUCommandBuffer(cmd);
      return;
    }
    if (swapchain_tex && sw_w > 0 && sw_h > 0) {
      ensure_depth_texture(sw_w, sw_h);
      SDL_GPUColorTargetInfo color_target{};
      color_target.texture = swapchain_tex;
      color_target.clear_color = SDL_FColor{clear_r, clear_g, clear_b, 1.0f};
      color_target.load_op = SDL_GPU_LOADOP_CLEAR;
      color_target.store_op = SDL_GPU_STOREOP_STORE;
      SDL_GPUDepthStencilTargetInfo depth_target{};
      depth_target.texture = static_cast<SDL_GPUTexture*>(depth_tex_);
      depth_target.clear_depth = 1.0f;
      depth_target.load_op = SDL_GPU_LOADOP_CLEAR;
      depth_target.store_op = SDL_GPU_STOREOP_DONT_CARE;
      SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, &depth_target);
      SDL_BindGPUGraphicsPipeline(pass, static_cast<SDL_GPUGraphicsPipeline*>(pipeline_));
      if (total_instances > 0) {
        SDL_GPUBuffer* buffers[4] = {
          static_cast<SDL_GPUBuffer*>(ssbo_[0]),
          static_cast<SDL_GPUBuffer*>(ssbo_[1]),
          static_cast<SDL_GPUBuffer*>(ssbo_[2]),
          static_cast<SDL_GPUBuffer*>(ssbo_[3])
        };
        SDL_BindGPUVertexStorageBuffers(pass, 0, buffers, 4);
        SDL_PushGPUVertexUniformData(cmd, 0, &camera, sizeof(CameraData));
        SDL_DrawGPUPrimitives(pass, 6, total_instances, 0, 0);
      }
      SDL_EndGPURenderPass(pass);
    }
    SDL_SubmitGPUCommandBuffer(cmd);
  }
} // namespace render
