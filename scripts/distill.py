import json
import os
import pathlib
import urllib.request
from typing import Optional

API_URL = os.getenv("TEACHER_API_URL", "http://127.0.0.1:8089/v1/chat/completions")
API_KEY = os.getenv("TEACHER_API_KEY", "gweshi-local")
MODEL_NAME = os.getenv("TEACHER_MODEL", "teacher")

SYSTEM_AGENT = (
    "You are Gweshi, a local coding agent.\n"
    "Follow formatting and output rules strictly."
)

# 50+ C++23 & Vulkan / macOS MoltenVK seed prompts
CREATE_TOPICS = [
    "Create include/vk_instance.hpp and src/vk_instance.cc using C++23 std::expected to initialize a VkInstance with VK_KHR_portability_enumeration enabled for macOS MoltenVK.",
    "Create include/vk_device.hpp and src/vk_device.cc that selects a physical GPU supporting Vulkan 1.3 dynamic rendering and creates a logical VkDevice with graphics and compute queues.",
    "Create include/vk_swapchain.hpp and src/vk_swapchain.cc implementing RAII swapchain creation and recreation in C++23.",
    "Create include/vk_buffer.hpp and src/vk_buffer.cc wrapping a VkBuffer and VkDeviceMemory with a template upload(std::span<const T>) method.",
    "Create include/vk_shader.hpp and src/vk_shader.cc that loads SPIR-V bytecode from disk using std::ifstream and creates a VkShaderModule returning std::expected<VkShaderModule, std::string>.",
    "Create include/vk_pipeline.hpp and src/vk_pipeline.cc building a Vulkan 1.3 graphics pipeline using VkPipelineRenderingCreateInfo (no render pass).",
    "Create include/vk_compute.hpp and src/vk_compute.cc for dispatching a Vulkan compute shader with push constants.",
    "Create include/vk_sync.hpp and src/vk_sync.cc managing per-frame VkFence, imageAvailable VkSemaphore, and renderFinished VkSemaphore.",
    "Create include/vk_commands.hpp and src/vk_commands.cc providing a one-shot command buffer helper submit_immediate(std::function<void(VkCommandBuffer)>).",
    "Create include/vk_image.hpp and src/vk_image.cc with pipeline barrier helpers using VkImageMemoryBarrier2 (synchronization2).",
    "Create include/vk_descriptors.hpp and src/vk_descriptors.cc implementing a descriptor pool and layout builder using C++23 designated initializers.",
    "Create include/camera.hpp and src/camera.cc implementing a perspective camera with reversed-Z depth projection matrix for Vulkan.",
    "Create shaders/triangle.vert and shaders/triangle.frag in GLSL 450 using gl_VertexIndex and push constants.",
    "Create shaders/particle.comp in GLSL 450 updating a storage buffer of particle positions and velocities.",
    "Create include/ring_buffer.hpp implementing a lock-free single-producer single-consumer ring buffer in C++23.",
    "Create include/arena.hpp implementing a fast linear memory arena allocator in C++23 using std::byte and std::align.",
    "Create include/thread_pool.hpp and src/thread_pool.cc using C++23 std::jthread and std::stop_token.",
    "Create include/timer.hpp implementing a high-resolution frame timer and rolling FPS counter using std::chrono::steady_clock.",
    "Create include/gltf_loader.hpp and src/gltf_loader.cc parsing vertex positions and indices into std::vector<float> and std::vector<uint32_t>.",
    "Create include/vk_texture.hpp and src/vk_texture.cc uploading RGBA8 pixel data via a staging buffer and generating mipmaps.",
    "Create include/vk_depth.hpp and src/vk_depth.cc creating a D32_SFLOAT depth attachment image and image view.",
    "Create include/vk_debug.hpp and src/vk_debug.cc configuring VK_EXT_debug_utils messenger callbacks routed to std::println.",
    "Create include/frustum.hpp implementing view-frustum plane extraction and AABB culling in C++23.",
    "Create include/mesh.hpp defining a Vertex struct with static Vulkan binding and attribute description helpers.",
    "Create CMakeLists.txt for a C++23 Vulkan + GLFW + GLM project on macOS with Homebrew paths.",
    "Create include/vk_query.hpp and src/vk_query.cc using VkQueryPool timestamps to measure GPU pass execution time in milliseconds.",
    "Create include/vk_indirect.hpp and src/vk_indirect.cc populating VkDrawIndexedIndirectCommand buffers for GPU-driven rendering.",
    "Create include/file_watcher.hpp and src/file_watcher.cc polling shader modification timestamps using std::filesystem::last_write_time.",
    "Create include/vk_headless.hpp and src/vk_headless.cc setting up a windowless Vulkan compute context for offline GPU benchmarking.",
    "Create include/math_utils.hpp with constexpr matrix multiplication and quaternion-to-mat4 helpers in C++23.",
]

EDIT_CASES = [
    (
        "src/vk_instance.cc",
        "Enable VK_KHR_portability_enumeration so MoltenVK does not fail with VK_ERROR_INCOMPATIBLE_DRIVER on macOS",
        """VkInstanceCreateInfo create_info{};
create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
create_info.pApplicationInfo = &app_info;
create_info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
create_info.ppEnabledExtensionNames = extensions.data();""",
    ),
    (
        "src/vk_device.cc",
        "Enable Vulkan 1.3 dynamicRendering and synchronization2 features on VkPhysicalDeviceVulkan13Features",
        """VkPhysicalDeviceVulkan13Features features13{};
features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;""",
    ),
    (
        "src/vk_swapchain.cc",
        "Prefer VK_PRESENT_MODE_MAILBOX_KHR when available and fall back to VK_PRESENT_MODE_FIFO_KHR",
        """VkPresentModeKHR choose_present_mode(std::span<const VkPresentModeKHR> modes) {
    return VK_PRESENT_MODE_FIFO_KHR;
}""",
    ),
    (
        "src/vk_buffer.cc",
        "Add proper RAII move constructor and move assignment so VkBuffer is not double-freed",
        """Buffer::~Buffer() {
    if (buffer_ != VK_NULL_HANDLE) {
        vkDestroyBuffer(device_, buffer_, nullptr);
    }
}""",
    ),
    (
        "src/vk_pipeline.cc",
        "Enable backface culling with counter-clockwise front face in VkPipelineRasterizationStateCreateInfo",
        """VkPipelineRasterizationStateCreateInfo rasterizer{};
rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
rasterizer.lineWidth = 1.0f;
rasterizer.cullMode = VK_CULL_MODE_NONE;
rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;""",
    ),
    (
        "src/vk_sync.cc",
        "Create VkFence in signaled state so the first frame does not deadlock on vkWaitForFences",
        """VkFenceCreateInfo fence_info{};
fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;""",
    ),
    (
        "src/vk_commands.cc",
        "Use VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT when beginning immediate command buffer",
        """VkCommandBufferBeginInfo begin_info{};
begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;""",
    ),
    (
        "src/vk_shader.cc",
        "Check that SPIR-V file size is a multiple of 4 bytes before creating VkShaderModule",
        """std::ifstream file(path, std::ios::ate | std::ios::binary);
if (!file.is_open()) {
    return std::unexpected("Failed to open shader file");
}
size_t file_size = static_cast<size_t>(file.tellg());""",
    ),
    (
        "src/vk_render.cc",
        "Clear color attachment to dark slate blue (0.05f, 0.08f, 0.14f, 1.0f) in VkRenderingAttachmentInfo",
        """VkRenderingAttachmentInfo color_attachment{};
color_attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
color_attachment.imageView = swapchain_views[image_index];
color_attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
color_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
color_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;""",
    ),
    (
        "src/vk_compute.cc",
        "Add a compute-to-vertex storage buffer memory barrier using VkBufferMemoryBarrier2",
        """void dispatch_particles(VkCommandBuffer cmd, VkPipeline pipeline, uint32_t group_count) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdDispatch(cmd, group_count, 1, 1);
}""",
    ),
    (
        "src/thread_pool.cc",
        "Wake all worker threads in destructor before joining std::jthread workers",
        """ThreadPool::~ThreadPool() {
    workers_.clear();
}""",
    ),
    (
        "src/arena.cc",
        "Return std::unexpected when requested allocation exceeds remaining arena capacity",
        """std::expected<void*, std::string> Arena::allocate(std::size_t bytes, std::size_t alignment) {
    void* ptr = buffer_ + offset_;
    offset_ += bytes;
    return ptr;
}""",
    ),
    (
        "src/vk_texture.cc",
        "Set maxAnisotropy to physical device limits maxSamplerAnisotropy in VkSamplerCreateInfo",
        """VkSamplerCreateInfo sampler_info{};
sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
sampler_info.magFilter = VK_FILTER_LINEAR;
sampler_info.minFilter = VK_FILTER_LINEAR;
sampler_info.anisotropyEnable = VK_FALSE;""",
    ),
    (
        "src/vk_swapchain.cc",
        "Handle VK_ERROR_OUT_OF_DATE_KHR and VK_SUBOPTIMAL_KHR by triggering swapchain recreation",
        """VkResult res = vkQueuePresentKHR(present_queue_, &present_info);
if (res != VK_SUCCESS) {
    std::println(std::cerr, "Present failed");
}""",
    ),
    (
        "src/vk_depth.cc",
        "Enable depth test and depth write with VK_COMPARE_OP_GREATER_OR_EQUAL for reversed-Z",
        """VkPipelineDepthStencilStateCreateInfo depth_stencil{};
depth_stencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
depth_stencil.depthTestEnable = VK_FALSE;
depth_stencil.depthWriteEnable = VK_FALSE;""",
    ),
    (
        "src/vk_descriptors.cc",
        "Add VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT flag to VkDescriptorPoolCreateInfo",
        """VkDescriptorPoolCreateInfo pool_info{};
pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
pool_info.poolSizeCount = static_cast<uint32_t>(sizes.size());
pool_info.pPoolSizes = sizes.data();
pool_info.maxSets = max_sets;""",
    ),
    (
        "src/camera.cc",
        "Clamp pitch angle between -89.0f and +89.0f degrees to prevent gimbal flip",
        """void Camera::rotate(float yaw_delta, float pitch_delta) {
    yaw_ += yaw_delta;
    pitch_ += pitch_delta;
}""",
    ),
    (
        "src/vk_query.cc",
        "Convert raw timestamp ticks to milliseconds using timestampPeriod from VkPhysicalDeviceLimits",
        """double elapsed_ms(uint64_t start_tick, uint64_t end_tick) {
    return static_cast<double>(end_tick - start_tick);
}""",
    ),
    (
        "src/file_watcher.cc",
        "Ignore non-existent paths gracefully using std::error_code in has_changed()",
        """bool FileWatcher::has_changed() {
    auto current = std::filesystem::last_write_time(path_);
    if (current != last_time_) {
        last_time_ = current;
        return true;
    }
    return false;
}""",
    ),
    (
        "src/vk_debug.cc",
        "Filter out verbose INFO messages and log only WARNING and ERROR validation messages",
        """VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void*
) {
    std::println(std::cerr, "[Vulkan] {}", data->pMessage);
    return VK_FALSE;
}""",
    ),
    (
        "src/vk_indirect.cc",
        "Ensure indirect draw buffer includes VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT",
        """VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;""",
    ),
    (
        "src/ring_buffer.cc",
        "Use std::memory_order_acquire and std::memory_order_release on head and tail atomics",
        """bool RingBuffer::push(int value) {
    size_t head = head_.load();
    size_t next = (head + 1) % capacity_;
    if (next == tail_.load()) return false;
    data_[head] = value;
    head_.store(next);
    return true;
}""",
    ),
    (
        "src/gltf_loader.cc",
        "Validate that bufferView byteOffset + byteLength does not exceed binary buffer size",
        """const uint8_t* ptr = bin_data.data() + byte_offset;""",
    ),
    (
        "src/vk_headless.cc",
        "Select discrete GPU first when multiple VkPhysicalDevices are enumerated",
        """VkPhysicalDevice pick_device(std::span devices) {
    return devices.front();
}""",
    ),
    (
        "src/vk_pipeline.cc",
        "Add dynamic viewport and scissor states to VkPipelineDynamicStateCreateInfo",
        """std::array<VkDynamicState, 1> dynamic_states = {VK_DYNAMIC_STATE_VIEWPORT};""",
    ),
]

def call_teacher(user_prompt: str, max_tokens: int = 2048) -> Optional[str]:
    payload = json.dumps({
        "model": MODEL_NAME,
        "messages": [
            {"role": "system", "content": SYSTEM_AGENT},
            {"role": "user", "content": user_prompt},
        ],
        "temperature": 0.2,
        "max_tokens": max_tokens,
        "stream": False,
    }).encode("utf-8")
    
    req = urllib.request.Request(
        API_URL,
        data=payload,
        headers={
            "Content-Type": "application/json",
            "Authorization": f"Bearer {API_KEY}",
        },
        method="POST",
    )
    
    try:
        with urllib.request.urlopen(req, timeout=180) as resp:
            data = json.loads(resp.read().decode("utf-8"))
            return data["choices"][0]["message"]["content"].strip()
    except Exception as exc:
        print(f"  [!] Request failed: {exc}")
        return None

def is_valid_create(output: str) -> bool:
    return (
        "<<<FILE:" in output
        and "<<<END_FILE>>>" in output
        and "```" not in output
    )

def is_valid_edit(output: str, original_snippet: str) -> bool:
    if "<<<<<<< SEARCH" not in output or "=======" not in output or ">>>>>>> REPLACE" not in output:
        return False
    if "```" in output:
        return False
    # Verify extracted SEARCH text actually matches the input file
    try:
        after_search = output.split("<<<<<<< SEARCH", 1)[1]
        search_block = after_search.split("=======", 1)[0].strip("\r\n")
        return bool(search_block) and (search_block in original_snippet)
    except Exception:
        return False

def main() -> None:
    out_path = pathlib.Path.home() / ".gweshi" / "dataset.jsonl"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    saved = 0
    total = len(CREATE_TOPICS) + len(EDIT_CASES)
    print(f"Distilling {total} C++23 & Vulkan examples from {API_URL} -> {out_path}\n")
    
    with out_path.open("a", encoding="utf-8") as f:
        # 1. Distill multi-file creation examples
        for idx, topic in enumerate(CREATE_TOPICS, 1):
            user_prompt = (
                "Generate one or more files according to the user's request.\n\n"
                "PROJECT CONTEXT:\nC++23 Vulkan 1.3 engine targeting macOS MoltenVK.\n\n"
                f"USER REQUEST:\n{topic}\n\n"
                "Output ONLY file blocks using this exact format:\n\n"
                "<<<FILE: relative/path/to/file.ext>>>\n"
                "file contents here\n"
                "<<<END_FILE>>>\n\n"
                "Rules:\n"
                "- Use relative paths inside the project directory.\n"
                "- Do not include markdown code fences around the file contents.\n"
                "- Do not include any conversational text outside the <<<FILE: ...>>> blocks."
            )
            print(f"[{idx}/{total}] CREATE: {topic[:65]}...")
            reply = call_teacher(user_prompt, max_tokens=2048)
            
            if reply and is_valid_create(reply):
                record = {
                    "task": "create",
                    "messages": [
                        {"role": "system", "content": SYSTEM_AGENT},
                        {"role": "user", "content": user_prompt},
                        {"role": "assistant", "content": reply},
                    ],
                }
                f.write(json.dumps(record) + "\n")
                f.flush()
                saved += 1
                print("  [✓] Saved")
            else:
                print("  [x] Rejected (format mismatch)")
        
        # 2. Distill SEARCH/REPLACE patch examples
        for offset, (path, request, snippet) in enumerate(EDIT_CASES, len(CREATE_TOPICS) + 1):
            user_prompt = (
                "Modify ONE file according to the user's request.\n\n"
                f"FILE:\n{path}\n\n"
                f"USER REQUEST:\n{request}\n\n"
                f"CURRENT FILE:\n--------------------\n{snippet}\n--------------------\n\n"
                "Return ONLY SEARCH/REPLACE blocks.\n\n"
                "Each block MUST use exactly this format:\n\n"
                "<<<<<<< SEARCH\n"
                "exact existing text from the file\n"
                "=======\n"
                "replacement text\n"
                ">>>>>>> REPLACE\n\n"
                "Rules:\n"
                "- Search text must match the current file exactly.\n"
                "- Make the smallest possible change.\n"
                "- Return no more than 3 blocks.\n"
                "- Do not repeat blocks.\n"
                "- Do not include file names.\n"
                "- Do not explain anything.\n"
                "- Do not use Markdown code fences."
            )
            print(f"[{offset}/{total}] EDIT:   {path} -> {request[:50]}...")
            reply = call_teacher(user_prompt, max_tokens=1024)
            
            if reply and is_valid_edit(reply, snippet):
                record = {
                    "task": "edit",
                    "messages": [
                        {"role": "system", "content": SYSTEM_AGENT},
                        {"role": "user", "content": user_prompt},
                        {"role": "assistant", "content": reply},
                    ],
                }
                f.write(json.dumps(record) + "\n")
                f.flush()
                saved += 1
                print("  [✓] Saved")
            else:
                print("  [x] Rejected (SEARCH mismatch or invalid format)")
    
    print(f"\nDone! Appended {saved}/{total} verified examples to {out_path}")

if __name__ == "__main__":
    main()
