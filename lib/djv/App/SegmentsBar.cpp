// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the DJV project.

#include <djv/App/SegmentsBar.h>

#include <djv/App/TagsModel.h>

#include <tlRender/UI/TimelineWidget.h>

#include <ftk/UI/DrawUtil.h>

#include <algorithm>

namespace djv
{
    namespace app
    {
        struct SegmentsBar::Private
        {
            std::weak_ptr<TagsModel> model;
            std::vector<Tag> tags;
            std::vector<Segment> segments;
            // The row each segment is drawn in: those that overlap are put
            // one under another.
            std::vector<int> lanes;
            int laneCount = 1;
            int filter = -1;
            std::weak_ptr<tl::ui::TimelineWidget> timelineWidget;
            double scale = 0.0;
            int scroll = 0;
            ftk::Box2I timelineGeometry;
            int selected = -1;
            std::pair<int64_t, int64_t> range = { 0, 0 };
            double rate = 24.0;
            SegmentMark mark;
            int64_t currentFrame = 0;
            int height = 14;
            int border = 1;

            std::shared_ptr<ftk::Observer<std::vector<Tag> > > tagsObserver;
            std::shared_ptr<ftk::Observer<std::vector<Segment> > > segmentsObserver;
            std::shared_ptr<ftk::Observer<int> > selectedObserver;
            std::shared_ptr<ftk::Observer<int> > filterObserver;
            std::shared_ptr<ftk::Observer<std::pair<int64_t, int64_t> > > rangeObserver;
            std::shared_ptr<ftk::Observer<SegmentMark> > markObserver;
            std::shared_ptr<ftk::Observer<int64_t> > currentFrameObserver;
            std::shared_ptr<ftk::Observer<bool> > hasFileObserver;
        };

        void SegmentsBar::_init(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<TagsModel>& model,
            const std::shared_ptr<tl::ui::TimelineWidget>& timelineWidget,
            const std::shared_ptr<IWidget>& parent)
        {
            IMouseWidget::_init(context, "djv::app::SegmentsBar", parent);
            FTK_P();
            setHStretch(ftk::Stretch::Expanding);
            _setMousePressEnabled(true);
            _setMouseHoverEnabled(true);
            setTooltip("Tagged segments. Click one to select it.");
            p.model = model;
            p.timelineWidget = timelineWidget;

            p.tagsObserver = ftk::Observer<std::vector<Tag> >::create(
                model->observeTags(),
                [this](const std::vector<Tag>& value)
                {
                    _p->tags = value;
                    setDrawUpdate();
                });
            p.segmentsObserver = ftk::Observer<std::vector<Segment> >::create(
                model->observeSegments(),
                [this](const std::vector<Segment>& value)
                {
                    _p->segments = value;
                    _lanesUpdate();
                    setDrawUpdate();
                });
            p.selectedObserver = ftk::Observer<int>::create(
                model->observeSelected(),
                [this](int value)
                {
                    _p->selected = value;
                    setDrawUpdate();
                });
            p.filterObserver = ftk::Observer<int>::create(
                model->observeFilter(),
                [this](int value)
                {
                    _p->filter = value;
                    _lanesUpdate();
                    setDrawUpdate();
                });
            p.rangeObserver = ftk::Observer<std::pair<int64_t, int64_t> >::create(
                model->observeRange(),
                [this](const std::pair<int64_t, int64_t>& value)
                {
                    _p->range = value;
                    setDrawUpdate();
                });
            p.markObserver = ftk::Observer<SegmentMark>::create(
                model->observeMark(),
                [this](const SegmentMark& value)
                {
                    _p->mark = value;
                    setDrawUpdate();
                });
            p.currentFrameObserver = ftk::Observer<int64_t>::create(
                model->observeCurrentFrame(),
                [this](int64_t value)
                {
                    _p->currentFrame = value;
                    setDrawUpdate();
                });
            p.hasFileObserver = ftk::Observer<bool>::create(
                model->observeHasFile(),
                [this](bool value)
                {
                    setVisible(value);
                });
        }

        SegmentsBar::SegmentsBar() :
            _p(new Private)
        {}

        SegmentsBar::~SegmentsBar()
        {}

        std::shared_ptr<SegmentsBar> SegmentsBar::create(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<TagsModel>& model,
            const std::shared_ptr<tl::ui::TimelineWidget>& timelineWidget,
            const std::shared_ptr<IWidget>& parent)
        {
            auto out = std::shared_ptr<SegmentsBar>(new SegmentsBar);
            out->_init(context, model, timelineWidget, parent);
            return out;
        }

        ftk::Size2I SegmentsBar::getSizeHint() const
        {
            return ftk::Size2I(100, _getHeight());
        }

        void SegmentsBar::sizeHintEvent(const ftk::SizeHintEvent& event)
        {
            IMouseWidget::sizeHintEvent(event);
            FTK_P();
            p.height = static_cast<int>(14 * event.displayScale);
            p.border = std::max(1, static_cast<int>(event.displayScale));
        }

        void SegmentsBar::tickEvent(
            bool parentsVisible,
            bool parentsEnabled,
            const ftk::TickEvent& event)
        {
            IMouseWidget::tickEvent(parentsVisible, parentsEnabled, event);
            FTK_P();
            if (auto model = p.model.lock())
            {
                const double rate = model->getRate();
                if (rate != p.rate)
                {
                    p.rate = rate;
                    setDrawUpdate();
                }
            }
            // Zoomed and scrolled with the timeline.
            if (auto timelineWidget = p.timelineWidget.lock())
            {
                const double scale = timelineWidget->getViewZoom();
                const int scroll = timelineWidget->getScrollPos().x;
                const ftk::Box2I& geometry = timelineWidget->getGeometry();
                if (scale != p.scale || scroll != p.scroll || geometry != p.timelineGeometry)
                {
                    p.scale = scale;
                    p.scroll = scroll;
                    p.timelineGeometry = geometry;
                    setDrawUpdate();
                }
            }
        }

        void SegmentsBar::_lanesUpdate()
        {
            FTK_P();
            const int laneCount = p.laneCount;
            p.lanes.assign(p.segments.size(), -1);
            p.laneCount = 1;
            // They come in order of their start.
            std::vector<int64_t> ends;
            for (size_t i = 0; i < p.segments.size(); ++i)
            {
                const Segment& s = p.segments[i];
                if (p.filter >= 0 && s.tag != p.filter)
                    continue;
                size_t lane = 0;
                while (lane < ends.size() && ends[lane] >= s.start)
                {
                    ++lane;
                }
                if (lane == ends.size())
                {
                    ends.push_back(s.end);
                }
                else
                {
                    ends[lane] = s.end;
                }
                p.lanes[i] = static_cast<int>(lane);
            }
            p.laneCount = std::max(static_cast<int>(ends.size()), 1);
            if (laneCount != p.laneCount)
            {
                setSizeUpdate();
            }
        }

        int SegmentsBar::_getHeight() const
        {
            FTK_P();
            return p.height + (std::min(p.laneCount, 4) - 1) * (p.height * 2 / 3);
        }

        ftk::Box2I SegmentsBar::_getBox(size_t i) const
        {
            FTK_P();
            const ftk::Box2I& g = getGeometry();
            const int inset = std::max(1, p.height / 5);
            const int h = g.h() - inset * 2;
            const int y0 = g.min.y + inset + h * p.lanes[i] / p.laneCount;
            const int y1 = g.min.y + inset + h * (p.lanes[i] + 1) / p.laneCount;
            const int x0 = _frameToX(p.segments[i].start);
            const int x1 = _frameToX(p.segments[i].end + 1);
            return ftk::Box2I(
                x0,
                y0,
                std::max(2, x1 - x0),
                std::max(1, y1 - y0 - (p.laneCount > 1 ? p.border : 0)));
        }

        int SegmentsBar::_frameToX(int64_t frame) const
        {
            FTK_P();
            const ftk::Box2I& g = getGeometry();
            const int64_t offset = frame - p.range.first;
            if (p.scale > 0.0 && p.rate > 0.0 && p.timelineGeometry.w() > 1)
            {
                return p.timelineGeometry.min.x - p.scroll +
                    static_cast<int>(offset / p.rate * p.scale);
            }
            const int64_t duration = p.range.second - p.range.first + 1;
            if (duration <= 0)
                return g.min.x;
            return g.min.x + static_cast<int>(offset * static_cast<double>(g.w()) / duration);
        }

        void SegmentsBar::drawEvent(const ftk::Box2I& drawRect, const ftk::DrawEvent& event)
        {
            IMouseWidget::drawEvent(drawRect, event);
            FTK_P();
            const ftk::Box2I& g = getGeometry();
            event.render->drawRect(g, event.style->getColorRole(ftk::ColorRole::Base));

            const int inset = std::max(1, p.height / 5);
            // The selected one last, over its neighbors.
            for (int pass = 0; pass < 2; ++pass)
            {
                for (size_t i = 0; i < p.segments.size(); ++i)
                {
                    const bool selected = static_cast<int>(i) == p.selected;
                    if (p.lanes[i] < 0 || selected != (1 == pass))
                        continue;
                    const Segment& s = p.segments[i];
                    const ftk::Box2I box = _getBox(i);
                    if (box.max.x < g.min.x || box.min.x > g.max.x)
                        continue;
                    if (selected)
                    {
                        event.render->drawRect(
                            ftk::Box2I(
                                box.min.x - p.border,
                                box.min.y - p.border,
                                box.w() + p.border * 2,
                                box.h() + p.border * 2),
                            ftk::Color4F(1.F, 1.F, 1.F));
                    }
                    event.render->drawRect(
                        box,
                        s.tag >= 0 && s.tag < static_cast<int>(p.tags.size()) ?
                            p.tags[s.tag].color :
                            ftk::Color4F(.5F, .5F, .5F));
                }
            }

            // The range being marked, not yet on a tag: gray with stripes.
            if (p.mark.hasStart)
            {
                const int x0 = _frameToX(p.mark.start);
                const int x1 = std::max(x0 + 2, _frameToX((p.mark.hasEnd ? p.mark.end : p.mark.start) + 1));
                const ftk::Box2I box(x0, g.min.y + inset, x1 - x0, g.h() - inset * 2);
                event.render->drawRect(box, ftk::Color4F(.45F, .45F, .45F));
                const int stripe = std::max(2, p.height / 3);
                // From the first stripe in view: zoomed in, the range can
                // be far wider than the window.
                const int skip = std::max(0, (g.min.x - box.min.x) / (stripe * 2));
                const int xMax = std::min(box.max.x, g.max.x);
                for (int x = box.min.x + skip * stripe * 2; x < xMax; x += stripe * 2)
                {
                    event.render->drawRect(
                        ftk::Box2I(x, box.min.y, std::min(stripe, box.max.x - x + 1), box.h()),
                        ftk::Color4F(.65F, .65F, .65F));
                }
            }

            // Current frame.
            const int x = _frameToX(p.currentFrame);
            event.render->drawRect(
                ftk::Box2I(x, g.min.y, p.border * 2, g.h()),
                event.style->getColorRole(ftk::ColorRole::Text));
        }

        int SegmentsBar::_hit(const ftk::V2I& pos) const
        {
            FTK_P();
            int out = -1;
            for (size_t i = 0; i < p.segments.size(); ++i)
            {
                if (p.lanes[i] < 0)
                    continue;
                const ftk::Box2I box = _getBox(i);
                if (pos.x >= box.min.x && pos.x <= box.max.x)
                {
                    // The one under the pointer, or with a single row, any
                    // height of the strip will do.
                    if (1 == p.laneCount || (pos.y >= box.min.y && pos.y <= box.max.y))
                    {
                        out = static_cast<int>(i);
                    }
                }
            }
            return out;
        }

        void SegmentsBar::mouseMoveEvent(ftk::MouseMoveEvent& event)
        {
            IMouseWidget::mouseMoveEvent(event);
            FTK_P();
            // The tooltip is the segment under the pointer, with its note.
            const int hit = _hit(event.pos);
            std::string tooltip = "Tagged segments. Click one to select it.";
            if (hit >= 0)
            {
                const Segment& s = p.segments[hit];
                const std::string tag = s.tag >= 0 && s.tag < static_cast<int>(p.tags.size()) ?
                    p.tags[s.tag].name :
                    std::string();
                tooltip = s.name + "  " + tag + "  " + std::to_string(s.start) + "-" + std::to_string(s.end);
                if (!s.note.empty())
                {
                    tooltip += "\n" + s.note;
                }
            }
            setTooltip(tooltip);
        }

        void SegmentsBar::mousePressEvent(ftk::MouseClickEvent& event)
        {
            IMouseWidget::mousePressEvent(event);
            FTK_P();
            event.accept = true;
            const int hit = _hit(event.pos);
            if (auto model = p.model.lock())
            {
                model->select(hit == p.selected ? -1 : hit);
            }
        }
    }
}
