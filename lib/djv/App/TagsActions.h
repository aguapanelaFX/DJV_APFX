// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the DJV project.

#pragma once

#include <djv/App/IActions.h>

namespace djv
{
    namespace app
    {
        class MainWindow;

        //! APFX tags actions: marking, the number keys, stepping between
        //! segments and looping one.
        class DJV_APP_API_TYPE TagsActions : public IActions
        {
            FTK_NON_COPYABLE(TagsActions);

        protected:
            void _init(
                const std::shared_ptr<ftk::Context>&,
                const std::shared_ptr<App>&,
                const std::shared_ptr<MainWindow>&);

            TagsActions();

        public:
            DJV_APP_API ~TagsActions();

            DJV_APP_API static std::shared_ptr<TagsActions> create(
                const std::shared_ptr<ftk::Context>&,
                const std::shared_ptr<App>&,
                const std::shared_ptr<MainWindow>&);

        private:
            FTK_PRIVATE();
        };
    }
}
