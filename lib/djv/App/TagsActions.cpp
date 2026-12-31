// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the DJV project.

#include <djv/App/TagsActions.h>

#include <djv/App/App.h>
#include <djv/App/MainWindow.h>
#include <djv/App/TagsModel.h>

#include <djv/UI/Viewport.h>

#include <ftk/Core/Format.h>

namespace djv
{
    namespace app
    {
        struct TagsActions::Private
        {
            std::shared_ptr<ftk::Observer<bool> > hasFileObserver;
        };

        void TagsActions::_init(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<App>& app,
            const std::shared_ptr<MainWindow>& mainWindow)
        {
            IActions::_init(context, app, "Tags");
            FTK_P();

            auto model = app->getTagsModel();
            std::weak_ptr<TagsModel> modelWeak(model);
            std::weak_ptr<MainWindow> mainWindowWeak(mainWindow);
            auto hint = [mainWindowWeak](const std::string& text)
            {
                auto mainWindow = mainWindowWeak.lock();
                if (mainWindow && !text.empty())
                {
                    mainWindow->getViewport()->showHint(text);
                }
            };

            // Register the commands and create the actions.
            auto add = [this, modelWeak](
                const std::string& name,
                const std::string& text,
                const std::string& doc,
                const std::function<void(const std::shared_ptr<TagsModel>&)>& func)
            {
                _addCommand(
                    name,
                    doc,
                    [modelWeak, func](const nlohmann::json&)
                    {
                        if (auto model = modelWeak.lock())
                        {
                            func(model);
                        }
                    });
                _actions[name] = ftk::Action::create(text, _command(name));
            };
            add("MarkStart", "Mark Start",
                "Mark the segment start at the current frame. With a segment selected, move its start.",
                [](const std::shared_ptr<TagsModel>& model) { model->markStart(); });
            add("MarkEnd", "Mark End",
                "Mark the segment end at the current frame. With a segment selected, move its end.",
                [](const std::shared_ptr<TagsModel>& model) { model->markEnd(); });
            add("ClearMark", "Clear Mark",
                "Clear the mark and deselect the segment.",
                [](const std::shared_ptr<TagsModel>& model)
                {
                    model->clearMark();
                    model->select(-1);
                });
            for (int i = 0; i < 9; ++i)
            {
                const std::string number = std::to_string(i + 1);
                add("Add" + number, "Add to Tag " + number,
                    "Add the marked range to tag " + number +
                    ". With nothing marked, move the selected segment to it.",
                    [i, hint](const std::shared_ptr<TagsModel>& model) { hint(model->assign(i)); });
            }
            add("Prev", "Previous Segment",
                "Go to the previous segment, of the tag shown.",
                [](const std::shared_ptr<TagsModel>& model) { model->step(false); });
            add("Next", "Next Segment",
                "Go to the next segment, of the tag shown.",
                [](const std::shared_ptr<TagsModel>& model) { model->step(true); });
            add("Undo", "Undo Tags",
                "Undo the last change to the tags or segments.",
                [](const std::shared_ptr<TagsModel>& model) { model->undo(); });

            // The exports, for scripts: the panel asks where and how.
            const std::string exportArguments =
                "The path is optional, e.g. { \"path\": \"shots.xml\", \"markers\": false }.";
            auto addExport = [this, modelWeak, hint, exportArguments](
                const std::string& name,
                const std::string& doc,
                const std::function<std::string(const std::shared_ptr<TagsModel>&, bool, const std::string&)>& func)
            {
                _addCommand(
                    name,
                    doc,
                    exportArguments,
                    [modelWeak, hint, func](const nlohmann::json& args)
                    {
                        if (auto model = modelWeak.lock())
                        {
                            const bool object = args.is_object();
                            hint(func(
                                model,
                                object && args.value("markers", false),
                                object ? args.value("path", std::string()) : std::string()));
                        }
                    });
            };
            addExport("ExportNuke", "Export a Nuke script of the segments.",
                [](const std::shared_ptr<TagsModel>& model, bool, const std::string& path)
                { return model->exportNuke(path); });
            addExport("ExportSOLVFX", "Export a SOLVFX script of the segments.",
                [](const std::shared_ptr<TagsModel>& model, bool, const std::string& path)
                { return model->exportSOLVFX(path); });
            addExport("ExportEDL", "Export an EDL of the segments, as cuts or markers.",
                [](const std::shared_ptr<TagsModel>& model, bool markers, const std::string& path)
                { return model->exportEDL(markers, path); });
            addExport("ExportXML", "Export a Final Cut Pro XML of the segments, as cuts or markers.",
                [](const std::shared_ptr<TagsModel>& model, bool markers, const std::string& path)
                { return model->exportXML(markers, path); });

            _addCommand(
                "Loop",
                "Loop the selected segment, or the one at the current frame. "
                "Again puts the in and out points back.",
                [modelWeak, hint](const nlohmann::json&)
                {
                    if (auto model = modelWeak.lock())
                    {
                        const bool value = !model->observeLoop()->get();
                        if (!model->setLoop(value))
                        {
                            hint("Select a segment to loop.");
                        }
                        else
                        {
                            hint(value ? "Looping the segment" : "Segment loop off");
                        }
                    }
                });
            _actions["Loop"] = ftk::Action::create("Loop Segment", _command("Loop"));

            // Register the shortcuts.
            for (const auto& action : _actions)
            {
                _addShortcut(action.first);
            }
            _shortcutsUpdate(app->getSettingsModel()->getShortcuts());

            p.hasFileObserver = ftk::Observer<bool>::create(
                model->observeHasFile(),
                [this](bool value)
                {
                    for (const auto& action : _actions)
                    {
                        action.second->setEnabled(value);
                    }
                });
        }

        TagsActions::TagsActions() :
            _p(new Private)
        {}

        TagsActions::~TagsActions()
        {}

        std::shared_ptr<TagsActions> TagsActions::create(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<App>& app,
            const std::shared_ptr<MainWindow>& mainWindow)
        {
            auto out = std::shared_ptr<TagsActions>(new TagsActions);
            out->_init(context, app, mainWindow);
            return out;
        }
    }
}
