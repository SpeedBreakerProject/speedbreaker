// Tests for gpu::target_layouts (runtime/gpu/target_layouts.h): which render
// targets change their images' layouts, that each layout is one its use
// allows, and that a target's image is always moved from the layout it is in;
// renderer.cpp is read to check that whatever touches a target's image goes
// by these rules. From the repo root:
//   clang++ -std=c++20 -O2 -UNDEBUG -Iruntime tests/target_layouts_test.cpp -o build/target_layouts_test
//   build/target_layouts_test runtime/gpu/renderer.cpp
#include <gpu/target_layouts.h>

#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

using namespace gpu::target_layouts;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void Choice()
{
    CHECK(Which(nullptr, true, false) == kBoth, "an Intel integrated GPU");
    CHECK(Which(nullptr, false, false) == kNone, "every other GPU: GENERAL, as before");
    for (int n = 0; n < 4; n++)
    {
        const char v[2] = { char('0' + n), 0 };
        CHECK(Which(v, true, false) == n && Which(v, false, false) == n, "NFSMW_TARGET_LAYOUTS=%s forces it", v);
        CHECK(Which(v, true, true) == kNone && Which(v, false, true) == kNone, "4-sample images and the checking aids know GENERAL only");
    }
    for (const char* other : { "", "4", "30", "on", "-1" })
        CHECK(Which(other, true, false) == kBoth && Which(other, false, false) == kNone, "\"%s\" isn't a choice", other);
    CHECK(On(kBoth, true) && On(kBoth, false) && On(kDepth, true) && !On(kDepth, false) && On(kColour, false) && !On(kColour, true) && !On(kNone, true) &&
        !On(kNone, false), "which targets");
}

// The layouts Vulkan allows for each use of a target's image here.
static bool Samples(VkImageLayout l, bool depth)
{
    return l == VK_IMAGE_LAYOUT_GENERAL || l == (depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}
static bool Draws(VkImageLayout l, bool depth)
{
    return l == VK_IMAGE_LAYOUT_GENERAL || l == (depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}

// Images as a driver sees them: every move must start where the image is.
struct Book
{
    std::map<VkImage, VkImageLayout> at;
    int moves = 0;
    bool Apply(const Moves& m)
    {
        bool ok = true;
        for (uint32_t i = 0; i < m.count; i++, moves++)
        {
            const VkImageMemoryBarrier& b = m.list[i];
            ok = ok && (b.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED || at[b.image] == b.oldLayout) && b.newLayout != VK_IMAGE_LAYOUT_UNDEFINED;
            at[b.image] = b.newLayout;
        }
        return ok;
    }
};

static void Lives()
{
    const VkImage colour = VkImage(uintptr_t(0x10)), other = VkImage(uintptr_t(0x20)), depth = VkImage(uintptr_t(0x30)), copy = VkImage(uintptr_t(0x40));
    for (int which = 0; which < 4; which++)
    {
        for (bool d : { false, true })
        {
            CHECK(Samples(Rest(which, d), d), "%d: at rest it is sampled", which);
            CHECK(Draws(Draw(which, d), d), "%d: in a pass it is drawn into", which);
            CHECK((Rest(which, d) == VK_IMAGE_LAYOUT_GENERAL) == !On(which, d) && (Draw(which, d) == VK_IMAGE_LAYOUT_GENERAL) == !On(which, d),
                "%d: GENERAL throughout, or not at all", which);
        }
        Book book;
        for (VkImage i : { colour, other, depth, copy })
            book.at[i] = VK_IMAGE_LAYOUT_GENERAL;  // made and cleared
        Moves made(which);
        made.Add(colour, false, VK_IMAGE_LAYOUT_GENERAL, Rest(which, false));
        made.Add(other, false, VK_IMAGE_LAYOUT_GENERAL, Rest(which, false));
        made.Add(depth, true, VK_IMAGE_LAYOUT_GENERAL, Rest(which, true));
        CHECK(book.Apply(made), "%d: new targets", which);
        for (int pass = 0; pass < 6; pass++)
        {
            const bool whole = pass % 3 == 0;  // the pass clears all of them
            Moves draw(which), rest(which);
            for (VkImage i : { colour, other })
                draw.Add(i, false, whole ? VK_IMAGE_LAYOUT_UNDEFINED : Rest(which, false), Draw(which, false));
            draw.Add(depth, true, whole ? VK_IMAGE_LAYOUT_UNDEFINED : Rest(which, true), Draw(which, true));
            CHECK(book.Apply(draw), "%d: pass %d begins", which, pass);
            CHECK(Draws(book.at[colour], false) && Draws(book.at[other], false) && Draws(book.at[depth], true), "%d: in the pass", which);
            for (VkImage i : { colour, other })
                rest.Add(i, false, Draw(which, false), Rest(which, false));
            rest.Add(depth, true, Draw(which, true), Rest(which, true));
            CHECK(book.Apply(rest), "%d: pass %d ends", which, pass);
            CHECK(Samples(book.at[colour], false) && Samples(book.at[other], false) && Samples(book.at[depth], true), "%d: after it", which);
            CHECK(draw.count == uint32_t(which & kColour ? 2 : 0) + uint32_t(which & kDepth ? 1 : 0) && rest.count == draw.count, "%d: %u moves", which, draw.count);
        }
        // A lent depth image goes on in a copy.
        const VkImageLayout from = On(which, true) ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
        const VkImageLayout to = On(which, true) ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
        Moves before(which), after(which);
        before.Add(depth, true, Rest(which, true), from);
        before.Add(copy, true, VK_IMAGE_LAYOUT_UNDEFINED, to);
        after.Add(depth, true, from, Rest(which, true));
        after.Add(copy, true, to, Rest(which, true));
        CHECK(book.Apply(before) && book.Apply(after) && Samples(book.at[depth], true) && Samples(book.at[copy], true), "%d: a depth copy", which);
        CHECK(which || !book.moves, "no layout ever changes without it");
    }
    // A move as Vulkan wants it.
    Moves m(kBoth);
    m.Add(depth, true, VK_IMAGE_LAYOUT_UNDEFINED, Draw(kBoth, true));
    m.Add(colour, false, Rest(kBoth, false), Draw(kBoth, false));
    m.Add(colour, false, Rest(kBoth, false), Rest(kBoth, false));
    CHECK(m.count == 2, "a move to where it is is none");
    CHECK(m.list[0].subresourceRange.aspectMask == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) &&
        m.list[1].subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT, "depth and stencil move together");
    for (uint32_t i = 0; i < m.count; i++)
        CHECK(m.list[i].sType == VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER && !m.list[i].pNext && m.list[i].srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED &&
            m.list[i].dstQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED && m.list[i].subresourceRange.levelCount == 1 && m.list[i].subresourceRange.layerCount == 1 &&
            m.list[i].srcAccessMask && m.list[i].dstAccessMask, "move %u", i);
    for (int i = 0; i < 10; i++)
        m.Add(VkImage(uintptr_t(0x100 + i)), false, Rest(kBoth, false), Draw(kBoth, false));
    CHECK(m.count == 5, "never past its end");
}

// What is wrong with a renderer's text: "" if a target's image is only touched by the rules above.
static std::string Wrong(const std::string& s)
{
    auto count = [&](const std::string& what) { size_t n = 0; for (size_t at = 0; (at = s.find(what, at)) != std::string::npos; at++) n++; return n; };
    auto once = [&](const char* what) { return count(what) == 1; };
    if (!once("s_targetLayouts = gpu::target_layouts::Which(std::getenv(\"NFSMW_TARGET_LAYOUTS\"), IntelIntegratedGpu(),") ||
        !once("s_cubeAA == gpu::cube_aa::Mode::Msaa || s_cubeAAAlt || s_uaVerify || s_shadowVerify);"))
        return "the choice";
    if (!once("rest.Add(rt->image.image, depth, VK_IMAGE_LAYOUT_GENERAL, RestLayout(depth));"))
        return "a new target isn't put to rest";
    if (!once("ToGeneral(d->image.image, aspect, 1, RestLayout(true));"))
        return "a new pooled depth image isn't put to rest";
    // The pass: attachments, its beginning after a lent depth target got its own image, its end.
    if (!once("colors[i].imageLayout = DrawLayout(false);") || !once("ds.imageLayout = DrawLayout(true);"))
        return "a pass's attachments";
    const size_t lend = s.find("LendTargetWrite(depth, whole);"), draw = s.find("Moves draw(s_targetLayouts);"), info = s.find("VkRenderingInfoKHR ri{ VK_STRUCTURE_TYPE_RENDERING_INFO_KHR };", draw);
    const size_t begin = s.find("s_vk->cmdBeginRendering(s_cmd, &ri);", draw), barrier = s.find("draw.count, draw.list);", draw);
    if (lend == std::string::npos || draw == std::string::npos || info == std::string::npos || !(lend < draw && draw < barrier && barrier < info && info < begin))
        return "a pass's targets move after its depth image is settled and before it begins";
    if (!once("draw.Add(color[i]->image.image, false, from(*color[i], colors[i]), DrawLayout(false));") || !once("draw.Add(depth->image.image, true, from(*depth, ds), DrawLayout(true));"))
        return "a pass's beginning";
    if (!once("rest.Add(rt->image.image, false, DrawLayout(false), RestLayout(false));") || !once("rest.Add(s_passDepth->image.image, true, DrawLayout(true), RestLayout(true));"))
        return "a pass's end";
    // Contents may go only where the pass clears all of the image.
    const size_t from = s.find("auto from = [&](const RenderTarget& rt, const VkRenderingAttachmentInfoKHR& a) {");
    const std::string rule = from == std::string::npos ? "" : s.substr(from, 420);
    for (const char* part : { "a.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR", "s_passArea.offset.x == 0 && s_passArea.offset.y == 0", "s_passArea.extent.width == rt.width",
             "s_passArea.extent.height == rt.height ? VK_IMAGE_LAYOUT_UNDEFINED : RestLayout(rt.depth);" })
        if (rule.find(part) == std::string::npos)
            return std::string("which contents may go: ") + part;
    // Its readers: the resolves (at once, or a lent image's later) and draws.
    if (!once("source->sampleView, RestLayout(source->depth) };") || !once("L.src->sampleView, RestLayout(true) };"))
        return "a resolve's source";
    if (count("bind(ii, GetTexture(") != 1 || count("ii.imageView = GetTexture(") || !once("return { LendView(*t.lend, swizzle), true };") ||
        !once("return { resolved->depth->sampleView, true };") || !once("ii.imageLayout = RestLayout(true);"))
        return "a draw that samples a depth image";
    // The copy of a lent depth image.
    if (!once("copy.Add(old->image.image, true, RestLayout(true), fromLayout);") || !once("copy.Add(rt->image.image, true, VK_IMAGE_LAYOUT_UNDEFINED, toLayout);") ||
        !once("rest.Add(old->image.image, true, fromLayout, RestLayout(true));") || !once("rest.Add(rt->image.image, true, toLayout, RestLayout(true));") ||
        !once("vkCmdCopyImage(s_cmd, old->image.image, fromLayout, rt->image.image, toLayout, 1, &region);"))
        return "a lent depth image's copy";
    return "";
}

static void Renderer(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    CHECK(text.size() > 100000, "%s can't be read", path);
    const std::string wrong = Wrong(text);
    CHECK(wrong.empty(), "%s: %s", path, wrong.c_str());
    // The check sees each kind of slip.
    auto altered = [&](const char* from, const char* to) {
        std::string t = text;
        const size_t at = t.find(from);
        CHECK(at != std::string::npos, "not there to alter: %s", from);
        if (at != std::string::npos)
            t.replace(at, std::string(from).size(), to);
        return !Wrong(t).empty();
    };
    CHECK(altered("IntelIntegratedGpu(),\n                s_cubeAA", "true,\n                s_cubeAA"), "on for every GPU");
    CHECK(altered("|| s_uaVerify || s_shadowVerify);", "|| s_uaVerify);"), "a checking aid that knows GENERAL only");
    CHECK(altered("rest.Add(rt->image.image, depth, VK_IMAGE_LAYOUT_GENERAL, RestLayout(depth));", ""), "a new target left in GENERAL");
    CHECK(altered("ToGeneral(d->image.image, aspect, 1, RestLayout(true));", "ToGeneral(d->image.image, aspect, 1);"), "a pooled image left in GENERAL");
    CHECK(altered("ds.imageLayout = DrawLayout(true);", "ds.imageLayout = VK_IMAGE_LAYOUT_GENERAL;"), "an attachment in GENERAL");
    CHECK(altered("rest.Add(s_passDepth->image.image, true, DrawLayout(true), RestLayout(true));", ""), "a depth target left as an attachment");
    CHECK(altered("a.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR && ", ""), "a target's contents dropped without a clear");
    CHECK(altered("source->sampleView, RestLayout(source->depth) };", "source->sampleView, VK_IMAGE_LAYOUT_GENERAL };"), "a resolve reading in GENERAL");
    CHECK(altered("bind(ii, GetTexture(", "ii.imageView = (GetTexture("), "a draw's texture without its layout");
    CHECK(altered("return { LendView(*t.lend, swizzle), true };", "return LendView(*t.lend, swizzle);"), "a lent depth image taken for a colour one");
    CHECK(altered("rest.Add(old->image.image, true, fromLayout, RestLayout(true));", ""), "a copied depth image left as a copy's source");
}

int main(int argc, char** argv)
{
    Choice();
    Lives();
    if (argc > 1)
        Renderer(argv[1]);
    printf("target_layouts_test: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures != 0;
}
