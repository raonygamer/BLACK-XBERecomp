#include "d3d/backend/TemporalView.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace gpu::d3d12
{

    namespace
    {

        // further than this between two frames, in metres or in the cosine of the turn, is a cut
        constexpr double s_LongestStep = 3, s_SharpestTurn = 0.7;

        using Matrix = std::array<double, 16>;

        Matrix widen(const float (&values)[16])
        {
            Matrix out;
            std::copy(std::begin(values), std::end(values), out.begin());
            return out;
        }

        Matrix multiply(const Matrix& a, const Matrix& b)
        {
            Matrix out{};
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    for (int i = 0; i < 4; ++i)
                        out[r * 4 + c] += a[r * 4 + i] * b[i * 4 + c];
            return out;
        }

        // Gauss-Jordan with row pivoting; empty for a singular matrix
        std::optional<Matrix> invert(Matrix m)
        {
            Matrix out{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
            for (int column = 0; column < 4; ++column)
            {
                int pivot = column;
                for (int r = column + 1; r < 4; ++r)
                {
                    if (std::abs(m[r * 4 + column]) > std::abs(m[pivot * 4 + column]))
                        pivot = r;
                }
                if (!(std::abs(m[pivot * 4 + column]) > 1e-12))
                    return std::nullopt;
                for (int c = 0; c < 4; ++c)
                {
                    std::swap(m[column * 4 + c], m[pivot * 4 + c]);
                    std::swap(out[column * 4 + c], out[pivot * 4 + c]);
                }
                const double scale = 1 / m[column * 4 + column];
                for (int c = 0; c < 4; ++c)
                {
                    m[column * 4 + c] *= scale;
                    out[column * 4 + c] *= scale;
                }
                for (int r = 0; r < 4; ++r)
                {
                    const double factor = m[r * 4 + column];
                    if (r == column || factor == 0)
                        continue;
                    for (int c = 0; c < 4; ++c)
                    {
                        m[r * 4 + c] -= factor * m[column * 4 + c];
                        out[r * 4 + c] -= factor * out[column * 4 + c];
                    }
                }
            }
            return out;
        }

        // whether the second view stands or looks too far from the first to have followed it
        bool cut(const Matrix& before, const Matrix& after)
        {
            const auto first = invert(before), second = invert(after);
            if (!first || !second)
                return true;
            double distance = 0, turn = 0;
            for (int i = 0; i < 3; ++i)
            {
                const double step = (*second)[12 + i] - (*first)[12 + i];
                distance += step * step;
                turn += (*second)[8 + i] * (*first)[8 + i];
            }
            return distance > s_LongestStep * s_LongestStep || turn < s_SharpestTurn;
        }

    } // namespace

    void TemporalView::begin(std::shared_ptr<const blackout::Upscaler> upscaler, const blackout::UpscaleSizes& sizes, std::uint64_t present)
    {
        if (upscaler != m_Upscaler)
        {
            m_Seen.reset();
            m_Upscaled.reset();
        }
        m_Upscaler = std::move(upscaler);
        m_Sizes = sizes;
        m_Plan = {};
        m_Present = present;
        // a frame without a world before it, a menu or a film, is left alone
        m_Planned = m_Upscaler && m_Seen && *m_Seen + 1 == present && sizes.RenderWidth && sizes.RenderHeight &&
                    sizes.RenderWidth <= sizes.OutputWidth + 1 && sizes.RenderHeight <= sizes.OutputHeight + 1 && m_Upscaler->plan(sizes, present, m_Plan);
    }

    void TemporalView::see(const blackout::SceneCamera& camera, float minDepth, float maxDepth, std::uint64_t present)
    {
        const bool followed = m_Upscaled && *m_Upscaled + 1 == present;
        const auto view = widen(camera.View), previousView = widen(m_Camera.View);
        const auto current = invert(multiply(view, widen(camera.Projection)));
        m_Reset = !followed || !current || cut(previousView, view);
        m_Reprojection = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        if (!m_Reset)
        {
            const auto reprojection = multiply(*current, multiply(previousView, widen(m_Camera.Projection)));
            std::transform(reprojection.begin(), reprojection.end(), m_Reprojection.begin(), [](double value)
            {
                return static_cast<float>(value);
            });
        }
        m_Camera = camera;
        m_MinDepth = minDepth;
        m_MaxDepth = maxDepth;
        m_Seen = present;
    }

    void TemporalView::finish()
    {
        m_Planned = false;
        m_Upscaled = m_Present;
        m_Finished = std::chrono::steady_clock::now();
    }

    blackout::SceneCamera TemporalView::jittered(blackout::SceneCamera camera, float width, float height) const
    {
        // clip x and y gain a multiple of the view depth, which a left-handed projection puts into w
        camera.Projection[8] += 2 * m_Plan.JitterX / width;
        camera.Projection[9] -= 2 * m_Plan.JitterY / height;
        return camera;
    }

    float TemporalView::milliseconds() const
    {
        const auto elapsed = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - m_Finished).count();
        return std::clamp(elapsed, 0.1f, 100.f);
    }

} // namespace gpu::d3d12
