module;
#include <atomic>
#include <cstdint>
#include <format>

#include <EASTL/algorithm.h>
#include <EASTL/array.h>
#include <EASTL/fixed_vector.h>
#include <EASTL/span.h>
#include <EASTL/unique_ptr.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_filesystem.h>
#include <tracy/Tracy.hpp>

module gpu;
import aliases;
import clock;
import debug;
import thread_pool;
import window;

namespace render {

  namespace {

    struct CopySliceTask {
      eastl::span<const RenderSpan> spans;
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

          // Intersect [sp_start, sp_end) with task range [begin_idx, end_idx)
          const usize lo = eastl::max(sp_start, begin_idx);
          const usize hi = eastl::min(sp_end, end_idx);
          if (lo >= hi) continue;

          const usize local_off = lo - sp_start;
          const usize count = hi - lo;

          eastl::copy_n(spans[i].px + local_off, count, dst_x + lo);
          eastl::copy_n(spans[i].py + local_off, count, dst_y + lo);
          eastl::copy_n(spans[i].pz + local_off, count, dst_z + lo);
          eastl::copy_n(spans[i].radius + local_off, count, dst_r + lo);
        }
        remaining->fetch_sub(1, MEM_REL);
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

      eastl::array<char, 512> path{};
      auto fmt_res = std::format_to_n(
        path.data(),
        path.size() - 1,
        "{}{}{}",
        exe_dir,
        base_path,
        ext
      );
      *fmt_res.out = '\0';

      usize code_size = 0;
      void* code = SDL_LoadFile(path.data(), &code_size);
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

  /// Concrete `GpuDevice` backed by SDL3's GPU API.
  class GpuDeviceImpl final : public GpuDevice {
    core::ThreadPool& pool_;
    SDL_GPUDevice* device_ = nullptr;
    SDL_Window* window_ = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_ = nullptr;
    SDL_GPUTransferBuffer* transfer_buf_ = nullptr;
    SDL_GPUTexture* depth_tex_ = nullptr;
    eastl::array<SDL_GPUBuffer*, 4> ssbo_{}; // [px, py, pz, radius]
    uint32_t capacity_ = 0;
    uint32_t depth_w_ = 0;
    uint32_t depth_h_ = 0;

  public:
    GpuDeviceImpl(
      platform::Window& window,
      core::ThreadPool& thread_pool,
      debug::Logger& logger,
      const GpuConfig& cfg
    ) : pool_(thread_pool),
        window_(static_cast<SDL_Window*>(window.native_handle())) {
      if (!window_) {
        logger.critical("GpuDevice requires a valid platform::Window").flush();
        return;
      }

      SDL_GPUDevice* dev = SDL_CreateGPUDevice(
        SDL_GPU_SHADERFORMAT_SPIRV |
          SDL_GPU_SHADERFORMAT_DXIL |
          SDL_GPU_SHADERFORMAT_MSL,
        cfg.debug_mode,
        nullptr
      );
      if (!dev) {
        logger.critical("SDL_CreateGPUDevice failed: {}", SDL_GetError()).flush();
        return;
      }

      if (!SDL_ClaimWindowForGPUDevice(dev, window_)) {
        logger.critical(
          "SDL_ClaimWindowForGPUDevice failed: {}",
          SDL_GetError()
        ).flush();
        SDL_DestroyGPUDevice(dev);
        return;
      }

      if (!cfg.vsync) {
        SDL_SetGPUSwapchainParameters(
          dev,
          window_,
          SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
          SDL_GPU_PRESENTMODE_IMMEDIATE
        );
      }

      device_ = dev;

      if (!create_pipeline() || !ensure_buffers(INITIAL_CAPACITY)) {
        logger.critical(
          "Failed to initialize SDL_GPU pipeline/buffers: {}",
          SDL_GetError()
        ).flush();
        destroy();
        return;
      }

      logger.success(
        "Initialized SDL_GPU backend: {}",
        SDL_GetGPUDeviceDriver(dev)
      ).flush();
    }

    ~GpuDeviceImpl() override {
      destroy();
    }

  private:
    void destroy() noexcept {
      if (!device_) return;

      if (depth_tex_) {
        SDL_ReleaseGPUTexture(device_, depth_tex_);
        depth_tex_ = nullptr;
      }
      if (transfer_buf_) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer_buf_);
        transfer_buf_ = nullptr;
      }
      for (SDL_GPUBuffer*& buf : ssbo_) {
        if (buf) {
          SDL_ReleaseGPUBuffer(device_, buf);
          buf = nullptr;
        }
      }
      if (pipeline_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, pipeline_);
        pipeline_ = nullptr;
      }
      if (window_) {
        SDL_ReleaseWindowFromGPUDevice(device_, window_);
        window_ = nullptr;
      }
      SDL_DestroyGPUDevice(device_);
      device_ = nullptr;
      capacity_ = 0;
    }

    bool do_is_valid() const noexcept override {
      return device_ != nullptr;
    }

    const char* do_backend_name() const noexcept override {
      return device_ ? SDL_GetGPUDeviceDriver(device_) : "None";
    }

    bool create_pipeline() noexcept {
      SDL_GPUShader* vs = load_shader(
        device_,
        "shaders/sphere.vert",
        SDL_GPU_SHADERSTAGE_VERTEX,
        4,
        1
      );
      SDL_GPUShader* fs = load_shader(
        device_,
        "shaders/sphere.frag",
        SDL_GPU_SHADERSTAGE_FRAGMENT,
        0,
        0
      );
      if (!vs || !fs) {
        if (vs) SDL_ReleaseGPUShader(device_, vs);
        if (fs) SDL_ReleaseGPUShader(device_, fs);
        return false;
      }

      SDL_GPUColorTargetDescription color_desc{};
      color_desc.format = SDL_GetGPUSwapchainTextureFormat(device_, window_);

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
      pipe_info.target_info.depth_stencil_format =
        SDL_GPU_TEXTUREFORMAT_D24_UNORM;
      pipe_info.target_info.has_depth_stencil_target = true;

      pipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &pipe_info);

      SDL_ReleaseGPUShader(device_, vs);
      SDL_ReleaseGPUShader(device_, fs);
      return pipeline_ != nullptr;
    }

    bool ensure_buffers(uint32_t instance_capacity) noexcept {
      if (instance_capacity <= capacity_) return true;

      uint32_t new_cap = capacity_ > 0 ? capacity_ : INITIAL_CAPACITY;
      while (new_cap < instance_capacity) new_cap *= 2;

      if (transfer_buf_) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer_buf_);
        transfer_buf_ = nullptr;
      }
      for (SDL_GPUBuffer*& buf : ssbo_) {
        if (buf) {
          SDL_ReleaseGPUBuffer(device_, buf);
          buf = nullptr;
        }
      }

      const uint32_t col_bytes = new_cap * sizeof(float);

      // Single staging buffer holds all 4 SoA columns back-to-back
      SDL_GPUTransferBufferCreateInfo tb_info{};
      tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
      tb_info.size = col_bytes * 4;
      transfer_buf_ = SDL_CreateGPUTransferBuffer(device_, &tb_info);
      if (!transfer_buf_) return false;

      SDL_GPUBufferCreateInfo buf_info{};
      buf_info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
      buf_info.size = col_bytes;

      for (usize i = 0; i < 4; ++i) {
        ssbo_[i] = SDL_CreateGPUBuffer(device_, &buf_info);
        if (!ssbo_[i]) return false;
      }

      capacity_ = new_cap;
      return true;
    }

    void ensure_depth_texture(uint32_t width, uint32_t height) noexcept {
      if (depth_tex_ && depth_w_ == width && depth_h_ == height) return;

      if (depth_tex_) {
        SDL_ReleaseGPUTexture(device_, depth_tex_);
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

      depth_tex_ = SDL_CreateGPUTexture(device_, &tex_info);
      depth_w_ = width;
      depth_h_ = height;
    }

    void do_render_spheres(
      eastl::span<const RenderSpan> spans,
      const CameraData& camera,
      float clear_r,
      float clear_g,
      float clear_b
    ) noexcept override {
      ZoneScopedN("GpuDevice::render_spheres");
      if (!device_ || !window_ || !pipeline_) return;

      uint32_t total_instances = 0;
      for (const auto& sp : spans) total_instances += sp.count;

      SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
      if (!cmd) return;

      // 1. Stream SoA columns directly into cycled transfer buffer -> SSBOs
      if (total_instances > 0 && ensure_buffers(total_instances)) {
        ZoneScopedN("GpuDevice::upload_soa");
        auto* mapped = static_cast<float*>(
          SDL_MapGPUTransferBuffer(device_, transfer_buf_, true)
        );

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

          // 65,536 instances = 1 MB across 4 float columns
          constexpr usize CHUNK_INSTANCES = 65'536;
          constexpr usize MAX_SLICES = 32;

          const usize max_workers =
            eastl::min<usize>(pool_.thread_count() + 1, MAX_SLICES);
          const usize raw_slices =
            (stride + CHUNK_INSTANCES - 1) / CHUNK_INSTANCES;
          const usize num_slices =
            eastl::clamp<usize>(raw_slices, 1, max_workers);
          const usize slice_size = (stride + num_slices - 1) / num_slices;

          if (num_slices == 1) {
            std::atomic<uint32_t> dummy{1};
            CopySliceTask{
              spans,
              span_offsets.data(),
              dst_x,
              dst_y,
              dst_z,
              dst_r,
              0,
              stride,
              &dummy
            }.execute();
          } else {
            eastl::array<CopySliceTask, MAX_SLICES> tasks{};
            std::atomic<uint32_t> remaining{static_cast<uint32_t>(num_slices)};

            for (usize s = 0; s < num_slices; ++s) {
              const usize begin_idx = s * slice_size;
              const usize end_idx = eastl::min(begin_idx + slice_size, stride);
              tasks[s] = CopySliceTask{
                spans,
                span_offsets.data(),
                dst_x,
                dst_y,
                dst_z,
                dst_r,
                begin_idx,
                end_idx,
                &remaining
              };

              // Dispatch [0 .. num_slices - 2]; run final slice on main thread
              if (s + 1 < num_slices) {
                pool_.submit(core::Job(&run_copy_slice_task, &tasks[s]));
              }
            }

            tasks[num_slices - 1].execute();

            while (remaining.load(MEM_ACQ) != 0) {
              core::cpu_pause();
            }
          }

          SDL_UnmapGPUTransferBuffer(device_, transfer_buf_);
          SDL_GPUCopyPass* copy_pass = SDL_BeginGPUCopyPass(cmd);
          const uint32_t col_bytes = total_instances * sizeof(float);
          for (uint32_t i = 0; i < 4; ++i) {
            SDL_GPUTransferBufferLocation src{};
            src.transfer_buffer = transfer_buf_;
            src.offset = i * col_bytes;
            SDL_GPUBufferRegion dst{};
            dst.buffer = ssbo_[i];
            dst.offset = 0;
            dst.size = col_bytes;
            SDL_UploadToGPUBuffer(copy_pass, &src, &dst, true);
          }
          SDL_EndGPUCopyPass(copy_pass);
        }
      }

      // 2. Acquire swapchain texture and execute instanced draw call
      SDL_GPUTexture* swapchain_tex = nullptr;
      uint32_t sw_w = 0;
      uint32_t sw_h = 0;
      if (
        !SDL_WaitAndAcquireGPUSwapchainTexture(
          cmd,
          window_,
          &swapchain_tex,
          &sw_w,
          &sw_h
        )
      ) {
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
        depth_target.texture = depth_tex_;
        depth_target.clear_depth = 1.0f;
        depth_target.load_op = SDL_GPU_LOADOP_CLEAR;
        depth_target.store_op = SDL_GPU_STOREOP_DONT_CARE;

        SDL_GPURenderPass* pass =
          SDL_BeginGPURenderPass(cmd, &color_target, 1, &depth_target);
        SDL_BindGPUGraphicsPipeline(pass, pipeline_);
        if (total_instances > 0) {
          SDL_BindGPUVertexStorageBuffers(pass, 0, ssbo_.data(), 4);
          SDL_PushGPUVertexUniformData(cmd, 0, &camera, sizeof(CameraData));
          SDL_DrawGPUPrimitives(pass, 6, total_instances, 0, 0);
        }
        SDL_EndGPURenderPass(pass);
      }

      SDL_SubmitGPUCommandBuffer(cmd);
    }
  };

  eastl::unique_ptr<GpuDevice> GpuDevice::create(
    platform::Window& window,
    core::ThreadPool& thread_pool,
    debug::Logger& logger,
    const GpuConfig& cfg
  ) {
    return eastl::make_unique<GpuDeviceImpl>(
      window,
      thread_pool,
      logger,
      cfg
    );
  }

} // namespace render
