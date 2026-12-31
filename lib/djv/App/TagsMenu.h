// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the DJV project.

#pragma once

#include <djv/App/Export.h>
#include <djv/Models/Export.h>

#include <ftk/UI/Menu.h>

namespace djv
{
    namespace app
    {
        class App;
        class TagsActions;

        //! APFX tags menu.
        class DJV_APP_API_TYPE TagsMenu : public ftk::Menu
        {
            FTK_NON_COPYABLE(TagsMenu);

        protected:
            void _init(
                const std::shared_ptr<ftk::Context>&,
                const std::shared_ptr<App>&,
                const std::shared_ptr<TagsActions>&,
                const std::shared_ptr<IWidget>& parent);

            TagsMenu();

        public:
            DJV_APP_API ~TagsMenu();

            DJV_APP_API static std::shared_ptr<TagsMenu> create(
                const std::shared_ptr<ftk::Context>&,
                const std::shared_ptr<App>&,
                const std::shared_ptr<TagsActions>&,
                const std::shared_ptr<IWidget>& parent = nullptr);

        private:
            FTK_PRIVATE();
        };
    }
}
