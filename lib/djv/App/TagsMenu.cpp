// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the DJV project.

#include <djv/App/TagsMenu.h>

#include <djv/App/App.h>
#include <djv/App/TagsActions.h>

namespace djv
{
    namespace app
    {
        struct TagsMenu::Private
        {};

        void TagsMenu::_init(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<App>&,
            const std::shared_ptr<TagsActions>& tagsActions,
            const std::shared_ptr<IWidget>& parent)
        {
            Menu::_init(context, parent);

            auto actions = tagsActions->getActions();
            addAction(actions["MarkStart"]);
            addAction(actions["MarkEnd"]);
            addAction(actions["ClearMark"]);
            addDivider();
            auto addMenu = addSubMenu("Add to Tag");
            for (int i = 1; i <= 9; ++i)
            {
                addMenu->addAction(actions["Add" + std::to_string(i)]);
            }
            addDivider();
            addAction(actions["Prev"]);
            addAction(actions["Next"]);
            addAction(actions["Loop"]);
            addDivider();
            addAction(actions["Undo"]);
        }

        TagsMenu::TagsMenu() :
            _p(new Private)
        {}

        TagsMenu::~TagsMenu()
        {}

        std::shared_ptr<TagsMenu> TagsMenu::create(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<App>& app,
            const std::shared_ptr<TagsActions>& tagsActions,
            const std::shared_ptr<IWidget>& parent)
        {
            auto out = std::shared_ptr<TagsMenu>(new TagsMenu);
            out->_init(context, app, tagsActions, parent);
            return out;
        }
    }
}
