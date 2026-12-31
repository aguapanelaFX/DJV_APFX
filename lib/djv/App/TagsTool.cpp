// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the DJV project.

#include <djv/App/TagsTool.h>

#include <djv/App/App.h>
#include <djv/App/TagsModel.h>

#include <djv/Models/ColorModel.h>
#include <djv/Models/SettingsModel.h>

#include <tlRender/Timeline/Player.h>
#include <tlRender/UI/ThumbnailColors.h>
#include <tlRender/UI/ThumbnailSystem.h>

#include <ftk/UI/Action.h>
#include <ftk/UI/ColorSwatch.h>
#include <ftk/UI/FileBrowser.h>
#include <ftk/UI/Menu.h>
#include <ftk/UI/ComboBox.h>
#include <ftk/UI/DialogSystem.h>
#include <ftk/UI/Divider.h>
#include <ftk/UI/IntEdit.h>
#include <ftk/UI/Label.h>
#include <ftk/UI/LineEdit.h>
#include <ftk/UI/PushButton.h>
#include <ftk/UI/RowLayout.h>
#include <ftk/UI/ToolButton.h>
#include <ftk/Core/Context.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/Path.h>

#include <algorithm>
#include <chrono>
#include <map>

namespace djv
{
    namespace app
    {
        namespace
        {
            void clearLayout(const std::shared_ptr<ftk::IWidget>& layout)
            {
                const auto children = layout->getChildren();
                for (const auto& child : children)
                {
                    child->setParent(nullptr);
                }
            }

            //! The thumbnails read so far, by frame. The rows are made again
            //! for every edit, and would otherwise flash.
            typedef std::map<int64_t, std::shared_ptr<ftk::Image> > ThumbnailCache;

            //! The middle frame of a segment, in the viewer's color.
            class SegmentThumbnail : public ftk::IWidget
            {
                FTK_NON_COPYABLE(SegmentThumbnail);

            protected:
                SegmentThumbnail() = default;

            public:
                ~SegmentThumbnail()
                {
                    _cancel();
                }

                static std::shared_ptr<SegmentThumbnail> create(
                    const std::shared_ptr<ftk::Context>& context,
                    const ftk::Path& path,
                    const OTIO_NS::RationalTime& time,
                    const tl::IOOptions& ioOptions,
                    const std::shared_ptr<ThumbnailCache>& cache,
                    const std::shared_ptr<tl::ui::ThumbnailColors>& colors,
                    const std::shared_ptr<IWidget>& parent)
                {
                    auto out = std::shared_ptr<SegmentThumbnail>(new SegmentThumbnail);
                    out->_init(context, "djv::app::SegmentThumbnail", parent);
                    out->_path = path;
                    out->_time = time;
                    out->_ioOptions = ioOptions;
                    out->_cache = cache;
                    out->_colors = colors;
                    return out;
                }

                ftk::Size2I getSizeHint() const override
                {
                    return ftk::Size2I(_height * 16 / 9, _height);
                }

                void sizeHintEvent(const ftk::SizeHintEvent& event) override
                {
                    IWidget::sizeHintEvent(event);
                    _height = static_cast<int>(36 * event.displayScale);
                }

                void tickEvent(
                    bool parentsVisible,
                    bool parentsEnabled,
                    const ftk::TickEvent& event) override
                {
                    IWidget::tickEvent(parentsVisible, parentsEnabled, event);
                    const int64_t frame = static_cast<int64_t>(_time.value());
                    if (!isClipped() &&
                        !_request.future.valid() &&
                        _cache->find(frame) == _cache->end())
                    {
                        if (auto context = getContext())
                        {
                            _request = context->getSystem<tl::ui::ThumbnailSystem>()->getThumbnail(
                                _path,
                                _height,
                                _time,
                                _ioOptions);
                        }
                    }
                    if (_request.future.valid() &&
                        _request.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    {
                        // Kept even when there is nothing, so it is asked
                        // for once.
                        (*_cache)[frame] = _request.future.get();
                        _request = tl::ui::ThumbnailRequest();
                        setDrawUpdate();
                    }
                }

                void clipEvent(const ftk::Box2I& clipRect, bool clipped) override
                {
                    IWidget::clipEvent(clipRect, clipped);
                    if (clipped)
                    {
                        _cancel();
                    }
                }

                void drawEvent(const ftk::Box2I& drawRect, const ftk::DrawEvent& event) override
                {
                    IWidget::drawEvent(drawRect, event);
                    const ftk::Box2I& g = getGeometry();
                    event.render->drawRect(g, ftk::Color4F(0.F, 0.F, 0.F));
                    const auto i = _cache->find(static_cast<int64_t>(_time.value()));
                    if (i == _cache->end() || !i->second)
                        return;
                    const ftk::Size2I& size = i->second->getSize();
                    const float w = size.w * i->second->getInfo().pixelAspectRatio;
                    const float h = size.h;
                    if (w <= 0.F || h <= 0.F)
                        return;
                    const float scale = std::min(g.w() / w, g.h() / h);
                    const ftk::Size2I fit(w * scale, h * scale);
                    ftk::ImageOptions imageOptions;
                    imageOptions.cache = false;
                    event.render->drawImage(
                        _colors->get(i->second),
                        ftk::Box2I(
                            g.min.x + (g.w() - fit.w) / 2,
                            g.min.y + (g.h() - fit.h) / 2,
                            fit.w,
                            fit.h),
                        ftk::Color4F(1.F, 1.F, 1.F),
                        imageOptions);
                }

            private:
                void _cancel()
                {
                    if (_request.future.valid())
                    {
                        const uint64_t id = _request.id;
                        _request = tl::ui::ThumbnailRequest();
                        if (auto context = getContext())
                        {
                            if (auto system = context->getSystem<tl::ui::ThumbnailSystem>())
                            {
                                system->cancelRequests({ id });
                            }
                        }
                    }
                }

                ftk::Path _path;
                OTIO_NS::RationalTime _time;
                tl::IOOptions _ioOptions;
                std::shared_ptr<ThumbnailCache> _cache;
                std::shared_ptr<tl::ui::ThumbnailColors> _colors;
                tl::ui::ThumbnailRequest _request;
                int _height = 36;
            };
        }

        struct TagsTool::Private
        {
            std::weak_ptr<App> app;
            std::shared_ptr<TagsModel> model;
            int filter = -1;
            std::shared_ptr<ThumbnailCache> thumbnails;
            std::shared_ptr<tl::ui::ThumbnailColors> thumbnailColors;
            std::vector<Tag> tags;
            std::vector<Segment> segments;
            int selected = -1;
            std::pair<int64_t, int64_t> range = { 0, 0 };
            bool tagsRebuild = true;
            bool segmentsRebuild = true;

            std::shared_ptr<ftk::VerticalLayout> tagsLayout;
            std::shared_ptr<ftk::PushButton> newTagButton;
            std::shared_ptr<ftk::PushButton> undoButton;
            std::shared_ptr<ftk::Label> markLabel;
            std::shared_ptr<ftk::PushButton> markStartButton;
            std::shared_ptr<ftk::PushButton> markEndButton;
            std::shared_ptr<ftk::PushButton> clearMarkButton;
            std::shared_ptr<ftk::Label> totalLabel;
            std::shared_ptr<ftk::Label> errorLabel;
            std::shared_ptr<ftk::ComboBox> filterComboBox;
            std::shared_ptr<ftk::ToolButton> prevButton;
            std::shared_ptr<ftk::ToolButton> nextButton;
            std::shared_ptr<ftk::PushButton> loopButton;
            std::shared_ptr<ftk::VerticalLayout> segmentsLayout;
            std::shared_ptr<ftk::PushButton> nukeButton;
            std::shared_ptr<ftk::PushButton> solvfxButton;
            std::shared_ptr<ftk::PushButton> edlButton;
            std::shared_ptr<ftk::PushButton> xmlButton;
            std::shared_ptr<ftk::Menu> menu;
            std::shared_ptr<ftk::Label> exportLabel;

            std::shared_ptr<ftk::Observer<std::vector<Tag> > > tagsObserver;
            std::shared_ptr<ftk::Observer<std::vector<Segment> > > segmentsObserver;
            std::shared_ptr<ftk::Observer<int> > selectedObserver;
            std::shared_ptr<ftk::Observer<int> > filterObserver;
            std::shared_ptr<ftk::Observer<bool> > loopObserver;
            std::shared_ptr<ftk::Observer<std::string> > errorObserver;
            std::shared_ptr<ftk::Observer<std::shared_ptr<tl::Player> > > playerObserver;
            std::shared_ptr<ftk::Observer<tl::OCIOOptions> > ocioOptionsObserver;
            std::shared_ptr<ftk::Observer<tl::LUTOptions> > lutOptionsObserver;
            std::shared_ptr<ftk::Observer<std::map<std::string, std::string> > > fileColorSpacesObserver;
            std::shared_ptr<ftk::Observer<std::pair<int64_t, int64_t> > > rangeObserver;
            std::shared_ptr<ftk::Observer<SegmentMark> > markObserver;
            SegmentMark mark;
        };

        void TagsTool::_init(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<App>& app,
            const std::shared_ptr<MainWindow>& mainWindow,
            const std::shared_ptr<IWidget>& parent)
        {
            IToolWidget::_init(
                context,
                app,
                mainWindow,
                "Tags",
                "Review",
                "djv::app::TagsTool",
                parent);
            FTK_P();

            p.app = app;
            p.model = app->getTagsModel();
            p.thumbnails = std::make_shared<ThumbnailCache>();
            p.thumbnailColors = std::make_shared<tl::ui::ThumbnailColors>();
            auto colorModel = app->getColorModel();
            p.thumbnailColors->setOCIOInputResolver(
                [colorModel](const std::string& path, const ftk::ImageTags& tags)
                {
                    return colorModel->resolveLayerInput(path, tags);
                });

            auto layout = ftk::VerticalLayout::create(context);
            layout->setMarginRole(ftk::SizeRole::MarginSmall);
            layout->setSpacingRole(ftk::SizeRole::SpacingSmall);

            ftk::Label::create(context, "Tags", layout);
            p.tagsLayout = ftk::VerticalLayout::create(context, layout);
            p.tagsLayout->setSpacingRole(ftk::SizeRole::SpacingTool);
            p.totalLabel = ftk::Label::create(context, layout);
            p.totalLabel->setTextRole(ftk::ColorRole::TextDisabled);
            auto hLayout = ftk::HorizontalLayout::create(context, layout);
            hLayout->setSpacingRole(ftk::SizeRole::SpacingSmall);
            p.newTagButton = ftk::PushButton::create(context, "New tag", hLayout);
            p.undoButton = ftk::PushButton::create(context, "Undo", hLayout);
            p.undoButton->setTooltip("Undo the last change to the tags or segments.");

            ftk::Divider::create(context, ftk::Orientation::Vertical, layout);
            hLayout = ftk::HorizontalLayout::create(context, layout);
            hLayout->setSpacingRole(ftk::SizeRole::SpacingSmall);
            p.markStartButton = ftk::PushButton::create(context, "Start  [", hLayout);
            p.markStartButton->setTooltip("Mark the segment start at the current frame ([ key).");
            p.markEndButton = ftk::PushButton::create(context, "End  ]", hLayout);
            p.markEndButton->setTooltip("Mark the segment end at the current frame (] key).");
            p.clearMarkButton = ftk::PushButton::create(context, "Clear", hLayout);
            p.clearMarkButton->setTooltip("Clear the mark and deselect the segment.");
            p.markLabel = ftk::Label::create(context, layout);
            p.markLabel->setWrapToFit(true);
            auto help = ftk::Label::create(
                context,
                "Mark with [ and ], then press 1 to 9 for the tag.\n"
                "Select a segment to edit it with [ and ].\n"
                "Up and Down step between segments, / loops one.\n"
                "I and O stay the normal in and out points.",
                layout);
            help->setTextRole(ftk::ColorRole::TextDisabled);
            help->setWrapToFit(true);

            ftk::Divider::create(context, ftk::Orientation::Vertical, layout);
            p.errorLabel = ftk::Label::create(context, layout);
            p.errorLabel->setWrapToFit(true);
            hLayout = ftk::HorizontalLayout::create(context, layout);
            hLayout->setSpacingRole(ftk::SizeRole::SpacingSmall);
            ftk::Label::create(context, "Segments:", hLayout);
            p.filterComboBox = ftk::ComboBox::create(context, hLayout);
            p.filterComboBox->setHStretch(ftk::Stretch::Expanding);
            p.filterComboBox->setTooltip(
                "Show one tag, here and on the strip. The exports have every segment.");
            p.prevButton = ftk::ToolButton::create(context, hLayout);
            p.prevButton->setIcon("ArrowLeft");
            p.prevButton->setTooltip("Previous segment (Up).");
            p.nextButton = ftk::ToolButton::create(context, hLayout);
            p.nextButton->setIcon("ArrowRight");
            p.nextButton->setTooltip("Next segment (Down).");
            p.loopButton = ftk::PushButton::create(context, "Loop", hLayout);
            p.loopButton->setCheckable(true);
            p.loopButton->setTooltip(
                "Loop the selected segment (/). Turning it off puts the in and "
                "out points back.");
            p.segmentsLayout = ftk::VerticalLayout::create(context, layout);
            p.segmentsLayout->setSpacingRole(ftk::SizeRole::SpacingTool);

            ftk::Divider::create(context, ftk::Orientation::Vertical, layout);
            hLayout = ftk::HorizontalLayout::create(context, layout);
            hLayout->setSpacingRole(ftk::SizeRole::SpacingSmall);
            p.nukeButton = ftk::PushButton::create(context, "Export Nuke", hLayout);
            p.nukeButton->setTooltip("Write <file>_tags.nk next to the file.");
            p.solvfxButton = ftk::PushButton::create(context, "Export SOLVFX", hLayout);
            p.solvfxButton->setTooltip(
                "Write <file>_solvfx.py next to the file.\n"
                "Run it with SOLVFX.exe -l <script> to build the project.");
            hLayout = ftk::HorizontalLayout::create(context, layout);
            hLayout->setSpacingRole(ftk::SizeRole::SpacingSmall);
            p.edlButton = ftk::PushButton::create(context, "Export EDL", hLayout);
            p.edlButton->setTooltip("CMX 3600 EDL for Premiere, Resolve and Avid, as cuts or markers.");
            p.xmlButton = ftk::PushButton::create(context, "Export XML", hLayout);
            p.xmlButton->setTooltip("Final Cut Pro 7 XML for Premiere and Resolve, as cuts or markers.");
            p.exportLabel = ftk::Label::create(context, layout);
            p.exportLabel->setWrapToFit(true);

            _setWidget(layout);

            std::weak_ptr<TagsModel> modelWeak(p.model);
            p.newTagButton->setClickedCallback(
                [modelWeak]
                {
                    if (auto model = modelWeak.lock())
                        model->addTag();
                });
            p.undoButton->setClickedCallback(
                [modelWeak]
                {
                    if (auto model = modelWeak.lock())
                        model->undo();
                });
            p.nukeButton->setClickedCallback(
                [this]
                {
                    auto model = _p->model;
                    _saveDialog(
                        "Export Nuke Script",
                        model->getExportPath("_tags.nk"),
                        ".nk",
                        "Nuke Script",
                        [model](const std::string& path) { return model->exportNuke(path); });
                });
            p.solvfxButton->setClickedCallback(
                [this]
                {
                    auto model = _p->model;
                    _saveDialog(
                        "Export SOLVFX Script",
                        model->getExportPath("_solvfx.py"),
                        ".py",
                        "SOLVFX Python Script",
                        [model](const std::string& path) { return model->exportSOLVFX(path); });
                });

            // Cuts or markers, asked in a menu under the button.
            auto askCutsOrMarkers = [this](
                const std::shared_ptr<ftk::PushButton>& button,
                const std::function<void(bool)>& exportFnc)
            {
                FTK_P();
                auto context = getContext();
                if (!context)
                    return;
                if (p.menu)
                {
                    p.menu->close();
                    return;
                }
                p.menu = ftk::Menu::create(context);
                p.menu->addAction(ftk::Action::create(
                    "As cuts (only the tagged shots)",
                    [exportFnc]
                    {
                        exportFnc(false);
                    }));
                p.menu->addAction(ftk::Action::create(
                    "As markers (whole cut, a marker per shot)",
                    [exportFnc]
                    {
                        exportFnc(true);
                    }));
                p.menu->setCloseCallback(
                    [this]
                    {
                        _p->menu.reset();
                    });
                p.menu->open(getWindow(), button->getGeometry());
            };
            p.edlButton->setClickedCallback(
                [this, askCutsOrMarkers]
                {
                    auto model = _p->model;
                    askCutsOrMarkers(
                        _p->edlButton,
                        [this, model](bool markers)
                        {
                            _saveDialog(
                                "Export EDL",
                                model->getExportPath(markers ? "_markers.edl" : "_cuts.edl"),
                                ".edl",
                                "EDL",
                                [model, markers](const std::string& path) { return model->exportEDL(markers, path); });
                        });
                });
            p.xmlButton->setClickedCallback(
                [this, askCutsOrMarkers]
                {
                    auto model = _p->model;
                    askCutsOrMarkers(
                        _p->xmlButton,
                        [this, model](bool markers)
                        {
                            _saveDialog(
                                "Export XML",
                                model->getExportPath(markers ? "_markers.xml" : "_cuts.xml"),
                                ".xml",
                                "Final Cut Pro XML",
                                [model, markers](const std::string& path) { return model->exportXML(markers, path); });
                        });
                });

            p.filterComboBox->setIndexCallback(
                [modelWeak](int value)
                {
                    if (auto model = modelWeak.lock())
                        model->setFilter(value - 1);
                });
            p.prevButton->setClickedCallback(
                [modelWeak]
                {
                    if (auto model = modelWeak.lock())
                        model->step(false);
                });
            p.nextButton->setClickedCallback(
                [modelWeak]
                {
                    if (auto model = modelWeak.lock())
                        model->step(true);
                });
            p.loopButton->setCheckedCallback(
                [this, modelWeak](bool value)
                {
                    if (auto model = modelWeak.lock())
                    {
                        if (!model->setLoop(value))
                        {
                            _p->loopButton->setChecked(false);
                        }
                    }
                });
            p.loopObserver = ftk::Observer<bool>::create(
                p.model->observeLoop(),
                [this](bool value)
                {
                    _p->loopButton->setChecked(value);
                });
            p.filterObserver = ftk::Observer<int>::create(
                p.model->observeFilter(),
                [this](int value)
                {
                    _p->filter = value;
                    _p->segmentsRebuild = true;
                });
            p.errorObserver = ftk::Observer<std::string>::create(
                p.model->observeError(),
                [this](const std::string& value)
                {
                    _p->errorLabel->setText(value);
                    _p->errorLabel->setVisible(!value.empty());
                });
            p.playerObserver = ftk::Observer<std::shared_ptr<tl::Player> >::create(
                app->observePlayer(),
                [this](const std::shared_ptr<tl::Player>&)
                {
                    // Another file, another set of pictures.
                    _p->thumbnails = std::make_shared<ThumbnailCache>();
                    _p->segmentsRebuild = true;
                });
            p.ocioOptionsObserver = ftk::Observer<tl::OCIOOptions>::create(
                colorModel->observeOCIOOptions(),
                [this](const tl::OCIOOptions& value)
                {
                    _p->thumbnailColors->setOCIOOptions(value);
                    _p->segmentsRebuild = true;
                });
            p.lutOptionsObserver = ftk::Observer<tl::LUTOptions>::create(
                colorModel->observeLUTOptions(),
                [this](const tl::LUTOptions& value)
                {
                    _p->thumbnailColors->setLUTOptions(value);
                    _p->segmentsRebuild = true;
                });
            p.fileColorSpacesObserver = ftk::Observer<std::map<std::string, std::string> >::create(
                colorModel->observeFileColorSpaces(),
                [this, colorModel](const std::map<std::string, std::string>&)
                {
                    // The colors are kept per picture; setting the resolver
                    // again has them made again.
                    _p->thumbnailColors->setOCIOInputResolver(
                        [colorModel](const std::string& path, const ftk::ImageTags& tags)
                        {
                            return colorModel->resolveLayerInput(path, tags);
                        });
                    _p->segmentsRebuild = true;
                });

            p.tagsObserver = ftk::Observer<std::vector<Tag> >::create(
                p.model->observeTags(),
                [this](const std::vector<Tag>& value)
                {
                    _p->tags = value;
                    _p->tagsRebuild = true;
                    _p->segmentsRebuild = true;
                });
            p.segmentsObserver = ftk::Observer<std::vector<Segment> >::create(
                p.model->observeSegments(),
                [this](const std::vector<Segment>& value)
                {
                    _p->segments = value;
                    // The tags have their totals.
                    _p->tagsRebuild = true;
                    _p->segmentsRebuild = true;
                });
            p.selectedObserver = ftk::Observer<int>::create(
                p.model->observeSelected(),
                [this](int value)
                {
                    _p->selected = value;
                    _p->segmentsRebuild = true;
                });
            p.rangeObserver = ftk::Observer<std::pair<int64_t, int64_t> >::create(
                p.model->observeRange(),
                [this](const std::pair<int64_t, int64_t>& value)
                {
                    _p->range = value;
                    _p->segmentsRebuild = true;
                });
            p.markObserver = ftk::Observer<SegmentMark>::create(
                p.model->observeMark(),
                [this](const SegmentMark& value)
                {
                    _p->mark = value;
                    _markLabelUpdate();
                });
            p.markStartButton->setClickedCallback(
                [modelWeak]
                {
                    if (auto model = modelWeak.lock())
                        model->markStart();
                });
            p.markEndButton->setClickedCallback(
                [modelWeak]
                {
                    if (auto model = modelWeak.lock())
                        model->markEnd();
                });
            p.clearMarkButton->setClickedCallback(
                [modelWeak]
                {
                    if (auto model = modelWeak.lock())
                    {
                        model->clearMark();
                        model->select(-1);
                    }
                });
        }

        TagsTool::TagsTool() :
            _p(new Private)
        {}

        TagsTool::~TagsTool()
        {}

        std::shared_ptr<TagsTool> TagsTool::create(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<App>& app,
            const std::shared_ptr<MainWindow>& mainWindow,
            const std::shared_ptr<IWidget>& parent)
        {
            auto out = std::shared_ptr<TagsTool>(new TagsTool);
            out->_init(context, app, mainWindow, parent);
            return out;
        }

        void TagsTool::tickEvent(
            bool parentsVisible,
            bool parentsEnabled,
            const ftk::TickEvent& event)
        {
            IToolWidget::tickEvent(parentsVisible, parentsEnabled, event);
            FTK_P();
            // Rebuilt here rather than in the observers: a row's own
            // callback changes the model, and the row must not be destroyed
            // while its callback is running.
            if (p.tagsRebuild)
            {
                p.tagsRebuild = false;
                _tagsRebuild();
            }
            if (p.segmentsRebuild)
            {
                p.segmentsRebuild = false;
                _segmentsRebuild();
                _markLabelUpdate();
            }
        }

        void TagsTool::_saveDialog(
            const std::string& title,
            const std::string& defaultPath,
            const std::string& ext,
            const std::string& label,
            const std::function<std::string(const std::string&)>& exportFnc)
        {
            FTK_P();
            auto context = getContext();
            if (!context || defaultPath.empty())
                return;
            // The system's own save dialog (every drive), starting in the
            // media's folder with the suggested name.
            auto fileBrowserSystem = context->getSystem<ftk::FileBrowserSystem>();
            const std::filesystem::path suggested = ftk::toFileSystem(defaultPath);
            ftk::FileBrowserOpenOptions options;
            options.title = title;
            options.path = suggested.parent_path();
            options.mode = ftk::FileBrowserMode::Save;
            options.fileName = ftk::fromFileSystem(suggested.filename());
            options.extensions = { ext };
            options.extensionsLabel = label;
            std::weak_ptr<TagsTool> weak(std::dynamic_pointer_cast<TagsTool>(shared_from_this()));
            fileBrowserSystem->open(
                getWindow(),
                [weak, exportFnc](const ftk::Path& value)
                {
                    const std::string path = value.get();
                    if (path.empty())
                        return;
                    const std::string result = exportFnc(path);
                    if (auto widget = weak.lock())
                    {
                        widget->_p->exportLabel->setText(result);
                    }
                },
                options);
        }

        void TagsTool::_markLabelUpdate()
        {
            FTK_P();
            std::string text;
            if (p.selected >= 0 && p.selected < static_cast<int>(p.segments.size()))
            {
                const Segment& s = p.segments[p.selected];
                text = ftk::Format("Editing {0}: [ and ] move its start and end ({1} - {2})").
                    arg(s.name).
                    arg(std::to_string(s.start)).
                    arg(std::to_string(s.end)).str();
            }
            else if (p.mark.hasStart)
            {
                text = ftk::Format("Marked {0} - {1} ({2} frames): press 1 to 9 for the tag").
                    arg(std::to_string(p.mark.start)).
                    arg(std::to_string(p.mark.end)).
                    arg(std::to_string(p.mark.end - p.mark.start + 1)).str();
            }
            else
            {
                text = "No range marked. Press [ and ].";
            }
            p.markLabel->setText(text);
        }

        void TagsTool::_tagsRebuild()
        {
            FTK_P();
            auto context = getContext();
            if (!context)
                return;
            clearLayout(p.tagsLayout);
            std::weak_ptr<TagsModel> modelWeak(p.model);
            for (size_t i = 0; i < p.tags.size(); ++i)
            {
                const int index = static_cast<int>(i);
                const Tag tag = p.tags[i];
                auto row = ftk::HorizontalLayout::create(context, p.tagsLayout);
                row->setSpacingRole(ftk::SizeRole::SpacingSmall);

                auto numberLabel = ftk::Label::create(
                    context,
                    i < 9 ? std::to_string(index + 1) : std::string(" "),
                    row);
                numberLabel->setTextRole(ftk::ColorRole::TextDisabled);
                numberLabel->setTooltip("The key that adds the marked range to this tag.");

                auto swatch = ftk::ColorSwatch::create(context, row);
                swatch->setColor(tag.color);
                swatch->setEditable(true);
                swatch->setTooltip("Click to change the color.");
                swatch->setCallback(
                    [modelWeak, index, tag](const ftk::Color4F& value)
                    {
                        if (auto model = modelWeak.lock())
                        {
                            Tag t = tag;
                            t.color = value;
                            model->setTag(index, t);
                        }
                    });

                auto nameEdit = ftk::LineEdit::create(context, row);
                nameEdit->setHStretch(ftk::Stretch::Expanding);
                nameEdit->setText(tag.name);
                nameEdit->setCallbackOnFocusLost(true);
                nameEdit->setCallback(
                    [modelWeak, index, tag](const std::string& value)
                    {
                        if (auto model = modelWeak.lock())
                        {
                            Tag t = tag;
                            t.name = value;
                            model->setTag(index, t);
                        }
                    });

                int shots = 0;
                int64_t frames = 0;
                for (const auto& segment : p.segments)
                {
                    if (segment.tag == index)
                    {
                        ++shots;
                        frames += segment.end - segment.start + 1;
                    }
                }
                auto totalLabel = ftk::Label::create(
                    context,
                    ftk::Format("{0} / {1} fr").arg(shots).arg(std::to_string(frames)).str(),
                    row);
                totalLabel->setTextRole(ftk::ColorRole::TextDisabled);
                totalLabel->setTooltip("Shots and frames with this tag.");

                auto addButton = ftk::ToolButton::create(context, row);
                addButton->setIcon("AddSmall");
                addButton->setTooltip(
                    i < 9 ?
                        ftk::Format("Add the marked range to this tag ({0}).").arg(index + 1).str() :
                        std::string("Add the marked range to this tag."));
                addButton->setClickedCallback(
                    [modelWeak, index]
                    {
                        if (auto model = modelWeak.lock())
                            model->addSegment(index);
                    });

                auto removeButton = ftk::ToolButton::create(context, row);
                removeButton->setIcon("CloseSmall");
                removeButton->setTooltip("Remove the tag and its segments.");
                removeButton->setClickedCallback(
                    [this, modelWeak, index, shots, tag]
                    {
                        auto model = modelWeak.lock();
                        if (!model)
                            return;
                        if (0 == shots)
                        {
                            model->removeTag(index);
                            return;
                        }
                        // It takes the segments with it.
                        if (auto context = getContext())
                        {
                            context->getSystem<ftk::DialogSystem>()->confirm(
                                "Remove Tag",
                                ftk::Format("Remove \"{0}\" and its {1} segments?").
                                    arg(tag.name).
                                    arg(shots),
                                getWindow(),
                                [modelWeak, index](bool value)
                                {
                                    auto model = modelWeak.lock();
                                    if (value && model)
                                    {
                                        model->removeTag(index);
                                    }
                                },
                                "Remove");
                        }
                    });
            }
            int64_t frames = 0;
            for (const auto& segment : p.segments)
            {
                frames += segment.end - segment.start + 1;
            }
            p.totalLabel->setText(ftk::Format("Total: {0} shots, {1} frames").
                arg(static_cast<int>(p.segments.size())).
                arg(std::to_string(frames)));
        }

        void TagsTool::_segmentsRebuild()
        {
            FTK_P();
            auto context = getContext();
            if (!context)
                return;
            clearLayout(p.segmentsLayout);
            std::vector<std::string> tagNames;
            for (const auto& tag : p.tags)
            {
                tagNames.push_back(tag.name);
            }
            std::vector<std::string> filterNames = { "All tags" };
            filterNames.insert(filterNames.end(), tagNames.begin(), tagNames.end());
            p.filterComboBox->setItems(filterNames);
            p.filterComboBox->setCurrentIndex(p.filter + 1);

            auto app = p.app.lock();
            auto player = app ? app->observePlayer()->get() : nullptr;
            const tl::IOOptions ioOptions = app ?
                app->getSettingsModel()->getIOOptions() :
                tl::IOOptions();
            p.thumbnailColors->prune();

            std::weak_ptr<TagsModel> modelWeak(p.model);
            bool first = true;
            for (size_t i = 0; i < p.segments.size(); ++i)
            {
                const int index = static_cast<int>(i);
                const Segment segment = p.segments[i];
                if (p.filter >= 0 && segment.tag != p.filter)
                    continue;
                if (!first)
                {
                    ftk::Divider::create(context, ftk::Orientation::Vertical, p.segmentsLayout);
                }
                first = false;
                // The edits name the segment rather than its place, and
                // change only their own value: moving a start puts the list
                // in another order, and one row can have two edits end at
                // once.
                const uint64_t id = segment.id;
                auto edit = [modelWeak, id](const std::function<void(Segment&)>& func)
                {
                    if (auto model = modelWeak.lock())
                        model->editSegment(id, func);
                };
                auto box = ftk::VerticalLayout::create(context, p.segmentsLayout);
                box->setSpacingRole(ftk::SizeRole::SpacingTool);

                // Line 1: select, color, name, tag, remove.
                auto row = ftk::HorizontalLayout::create(context, box);
                row->setSpacingRole(ftk::SizeRole::SpacingSmall);

                auto selectButton = ftk::ToolButton::create(context, row);
                selectButton->setCheckable(true);
                selectButton->setChecked(index == p.selected);
                selectButton->setIcon("Next");
                selectButton->setTooltip(
                    "Select: jump to the segment.\n"
                    "While selected, [ and ] set its start and end.");
                selectButton->setCheckedCallback(
                    [modelWeak, index](bool value)
                    {
                        if (auto model = modelWeak.lock())
                            model->select(value ? index : -1);
                    });

                auto swatch = ftk::ColorSwatch::create(context, row);
                swatch->setColor(segment.tag >= 0 && segment.tag < static_cast<int>(p.tags.size()) ?
                    p.tags[segment.tag].color :
                    ftk::Color4F(.5F, .5F, .5F));

                auto nameEdit = ftk::LineEdit::create(context, row);
                nameEdit->setHStretch(ftk::Stretch::Expanding);
                nameEdit->setText(segment.name);
                nameEdit->setCallbackOnFocusLost(true);
                nameEdit->setCallback(
                    [edit](const std::string& value)
                    {
                        edit([value](Segment& s) { s.name = value; });
                    });

                auto tagComboBox = ftk::ComboBox::create(context, tagNames, row);
                tagComboBox->setCurrentIndex(segment.tag);
                tagComboBox->setTooltip("The segment's tag.");
                tagComboBox->setIndexCallback(
                    [edit](int value)
                    {
                        edit([value](Segment& s) { s.tag = value; });
                    });

                auto removeButton = ftk::ToolButton::create(context, row);
                removeButton->setIcon("CloseSmall");
                removeButton->setTooltip("Remove the segment.");
                removeButton->setClickedCallback(
                    [modelWeak, id]
                    {
                        if (auto model = modelWeak.lock())
                            model->removeSegmentID(id);
                    });

                // Line 2: frames.
                row = ftk::HorizontalLayout::create(context, box);
                row->setSpacingRole(ftk::SizeRole::SpacingSmall);
                row->setMarginRole(ftk::SizeRole::None);
                if (player)
                {
                    SegmentThumbnail::create(
                        context,
                        player->getPath(),
                        OTIO_NS::RationalTime(
                            static_cast<double>(segment.start + (segment.end - segment.start) / 2),
                            p.model->getRate()),
                        ioOptions,
                        p.thumbnails,
                        p.thumbnailColors,
                        row);
                }
                auto startEdit = ftk::IntEdit::create(context, row);
                // Wide enough for frames counted from timecode.
                startEdit->setFormat("0000000");
                startEdit->setRange(static_cast<int>(p.range.first), static_cast<int>(p.range.second));
                startEdit->setValue(static_cast<int>(segment.start));
                startEdit->setTooltip("First frame.");
                startEdit->setCallback(
                    [edit](int value)
                    {
                        edit([value](Segment& s) { s.start = value; });
                    });
                ftk::Label::create(context, "-", row);
                auto endEdit = ftk::IntEdit::create(context, row);
                // Wide enough for frames counted from timecode.
                endEdit->setFormat("0000000");
                endEdit->setRange(static_cast<int>(p.range.first), static_cast<int>(p.range.second));
                endEdit->setValue(static_cast<int>(segment.end));
                endEdit->setTooltip("Last frame.");
                endEdit->setCallback(
                    [edit](int value)
                    {
                        edit([value](Segment& s) { s.end = value; });
                    });
                auto lengthLabel = ftk::Label::create(
                    context,
                    std::to_string(segment.end - segment.start + 1) + " fr",
                    row);
                lengthLabel->setTextRole(ftk::ColorRole::TextDisabled);

                // Line 3: note.
                auto noteEdit = ftk::LineEdit::create(context, box);
                noteEdit->setHStretch(ftk::Stretch::Expanding);
                noteEdit->setText(segment.note);
                noteEdit->setTooltip("Note, exported to Nuke, SOLVFX, the EDL and the XML.");
                noteEdit->setCallbackOnFocusLost(true);
                noteEdit->setCallback(
                    [edit](const std::string& value)
                    {
                        edit([value](Segment& s) { s.note = value; });
                    });

            }
            p.nukeButton->setEnabled(!p.segments.empty());
            p.solvfxButton->setEnabled(!p.segments.empty());
            p.edlButton->setEnabled(!p.segments.empty());
            p.xmlButton->setEnabled(!p.segments.empty());
        }
    }
}
