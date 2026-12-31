#include "Vulkan/Rendering/VulkanRenderer.h"
#include "AwlUI/Colour.h"
#include "Core/MapVisualizer.h"
#include "Vulkan/Rendering/FilmTarget.h"

#include <chrono>
#include <thread>

// Inside an ImGui frame, for its fonts, but with a list of its own to draw to: the film's pictures have their own size,
// and the window's are drawn as ever.
void VulkanRenderer::drawFilm() {
    using Clock = std::chrono::steady_clock;
    constexpr auto kAtOnce = std::chrono::milliseconds(60);   // then the window gets a turn, for its Cancel button
    MapVisualizer* map = getMapVisualizer();
    const auto size = map->filmSize();
    if (!size) return;
    if (!film_ || film_->size().width != size->width || film_->size().height != size->height) {
        film_ = std::make_unique<FilmTarget>();
        if (filmPass_ == VK_NULL_HANDLE ||
            !film_->make({vulkanDevice->getPhysicalDevice(), vulkanDevice->getLogicalDevice(), vulkanDevice->getGraphicsQueue(),
                          vulkanCommands->getCommandPool(), scenePass_, filmPass_, vulkanSwapchain->getImageFormat()},
                         size->width, size->height)) {
            film_.reset();
            map->filmFailed();
            return;
        }
    }
    const VkDevice device = vulkanDevice->getLogicalDevice();
    const auto began = Clock::now();
    while (Clock::now() - began < kAtOnce) {
        const auto next = map->nextFilmPicture();
        if (next == MapVisualizer::FilmPicture::None) break;
        if (next == MapVisualizer::FilmPicture::Soon) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        // What the pictures before were drawn from is written over
        vkQueueWaitIdle(vulkanDevice->getGraphicsQueue());
        ImDrawList list(ImGui::GetDrawListSharedData());
        ImDrawData over;
        const auto scene = [&](VkCommandBuffer cmd, VkExtent2D extent) { map->drawFilmScene(device, cmd, extent); };
        const ImVec2 area(static_cast<float>(size->width), static_cast<float>(size->height));
        list._ResetForNewFrame();
        list.PushTextureID(ImGui::GetIO().Fonts->TexID);
        list.PushClipRect(ImVec2(0, 0), area);
        map->drawOverFilm(&list, area);
        over.Valid = true;
        over.DisplaySize = area;
        over.FramebufferScale = ImVec2(1, 1);
        over.OwnerViewport = ImGui::GetMainViewport();
        over.AddDrawList(&list);
        if (hasSrgbSurface()) awlui::ConvertDrawDataToLinear(&over);
        FilmTarget::Pixels keep;
        if (next == MapVisualizer::FilmPicture::Keep) keep = [&](const uint8_t* pixels, bool bgra) { map->takeFilmPicture(pixels, bgra); };
        if (!film_->draw(scene, &over, keep)) {
            map->filmFailed();
            break;
        }
        map->showFilmPicture(film_->picture());
    }
}
