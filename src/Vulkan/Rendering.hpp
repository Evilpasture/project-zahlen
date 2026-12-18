// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp" // IWYU pragma: keep

// clang-format off
// IWYU pragma: begin_exports
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <functional>
#include <initializer_list>
#include <memory>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <atomic>

#include "Vulkan/Core/FrameConfig.hpp"
#include "Vulkan/Core/FrameStorage.hpp"

// clang-format off
#include "Vulkan/Core/Extensions.hpp"
#include "Vulkan/Core/Features.hpp"
#include "Vulkan/Core/DeviceConfigurator.hpp"
#include "Vulkan/Diagnostics/DebugNames.hpp"
#include "Vulkan/Pipeline/Vertex.hpp"
#include "Vulkan/Core/Handles.hpp"
#include "Vulkan/Core/Context.hpp"
#include "Vulkan/Execution/CommandRecorder.hpp"
#include "Vulkan/Execution/StreamCommandRecorder.hpp"
#include "Vulkan/Execution/RenderQueue.hpp"
#include "Vulkan/Execution/GPUPayload.hpp"
#include "Vulkan/Presentation/Swapchain.hpp"
#include "Vulkan/Execution/FrameSync.hpp"
#include "Vulkan/Execution/CommandPool.hpp"
#include "Vulkan/Pipeline/ShaderStages.hpp"
#include "Vulkan/Presentation/Surface.hpp"
#include "Vulkan/Memory/ImageView.hpp"
#include "Vulkan/Memory/ImageSlice.hpp"
#include "Vulkan/Memory/DeviceAddress.hpp"
#include "Vulkan/Memory/GeometryView.hpp"
#include "Vulkan/Memory/BufferSlice.hpp"
#include "Vulkan/Execution/Barriers.hpp"
#include "Vulkan/Pipeline/Types.hpp"
#include "Vulkan/Core/RenderCore.hpp"
#include "Vulkan/Graph/DynamicRendering.hpp"
#include "Vulkan/Pipeline/Sampler.hpp"
#include "Vulkan/Pipeline/DescriptorWrites.hpp"
#include "Vulkan/Pipeline/ReflectedLayout.hpp"
#include "Vulkan/Pipeline/PushDataLayout.hpp"
#include "Vulkan/Diagnostics/RayTracing.hpp"
#include "Vulkan/Execution/SemaphorePool.hpp"
#include "Vulkan/Memory/Allocator.hpp"
#include "Vulkan/Memory/TextureResource.hpp"
#include "Vulkan/Pipeline/DescriptorHeap.hpp"
#include "Vulkan/Pipeline/Specialization.hpp"
#include "Vulkan/Pipeline/ShaderProgram.hpp"
#include "Vulkan/Pipeline/Binaries.hpp"
#include "Vulkan/Pipeline/Builder.hpp"
#include "Vulkan/Pipeline/Graphics.hpp"
#include "Vulkan/Pipeline/HeapBindings.hpp"
#include "Vulkan/Execution/SecondaryPassContext.hpp"
#include "Vulkan/Pipeline/HeapMappingBuilder.hpp"
#include "Vulkan/Memory/RenderTarget.hpp"
#include "Vulkan/Memory/StagingContext.hpp"
#include "Vulkan/Execution/Commands.hpp"
#include "Vulkan/Memory/TextureUploader.hpp"
#include "Vulkan/Presentation/Pacer.hpp"
#include "Vulkan/Presentation/SwapchainPresenter.hpp"
#include "Vulkan/Execution/RecordingBatch.hpp"
#include "Vulkan/Execution/ParallelRecorder.hpp"
#include "Vulkan/Execution/ParallelDraw.hpp"
// clang-format on
// IWYU pragma: end_exports
