// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the DJV project.

#pragma once

#include <djv/App/Export.h>

#include <ftk/Core/Color.h>
#include <ftk/Core/Observable.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <cstdint>
#include <filesystem>
#include <functional>

namespace ftk
{
    class Context;
    class Path;
}

namespace djv
{
    namespace app
    {
        class App;

        //! APFX tag: a kind of work, like "Explosion".
        struct DJV_APP_API_TYPE Tag
        {
            std::string  name;
            ftk::Color4F color = ftk::Color4F(.5F, .5F, .5F);

            bool operator == (const Tag&) const = default;
        };

        //! APFX segment: a frame range of the loaded file with a tag.
        //! Frames are the frames DJV shows on the timeline.
        struct DJV_APP_API_TYPE Segment
        {
            std::string name;
            int         tag   = 0;
            int64_t     start = 0;
            int64_t     end   = 0;
            std::string note;

            //! Names the segment while the application runs, whatever its
            //! place in the list. Not saved.
            uint64_t    id    = 0;

            bool operator == (const Segment&) const = default;
        };

        //! APFX: the range being marked for a new segment, with its own
        //! keys ([ and ]), separate from the player's in and out points.
        struct DJV_APP_API_TYPE SegmentMark
        {
            bool    hasStart = false;
            bool    hasEnd   = false;
            int64_t start    = 0;
            int64_t end      = 0;

            bool operator == (const SegmentMark&) const = default;
        };

        //! APFX tags model: the tags and segments of the current file,
        //! saved next to it as "<file>.tags.json", and the exports to
        //! Nuke and SOLVFX.
        //!
        //! Marking has its own start and end ([ and ]), apart from the
        //! player's in and out points, which the tags never change. Adding
        //! a segment takes the mark and clears it. While a segment is
        //! selected, [ and ] edit its start and end.
        class DJV_APP_API_TYPE TagsModel : public std::enable_shared_from_this<TagsModel>
        {
            FTK_NON_COPYABLE(TagsModel);

        protected:
            void _init(
                const std::shared_ptr<ftk::Context>&,
                const std::shared_ptr<App>&);

            TagsModel();

        public:
            DJV_APP_API ~TagsModel();

            DJV_APP_API static std::shared_ptr<TagsModel> create(
                const std::shared_ptr<ftk::Context>&,
                const std::shared_ptr<App>&);

            //! The preset tag colors.
            DJV_APP_API static const std::vector<ftk::Color4F>& getPresetColors();

            DJV_APP_API std::shared_ptr<ftk::IObservable<std::vector<Tag> > > observeTags() const;
            DJV_APP_API std::shared_ptr<ftk::IObservable<std::vector<Segment> > > observeSegments() const;
            DJV_APP_API std::shared_ptr<ftk::IObservable<int> > observeSelected() const;
            DJV_APP_API std::shared_ptr<ftk::IObservable<bool> > observeHasFile() const;

            //! The tag shown, or -1 for all of them. The segments strip and
            //! list, and stepping between segments, follow it. The exports
            //! always have every segment.
            DJV_APP_API std::shared_ptr<ftk::IObservable<int> > observeFilter() const;
            DJV_APP_API void setFilter(int);

            //! What went wrong reading or saving the tags, or empty.
            DJV_APP_API std::shared_ptr<ftk::IObservable<std::string> > observeError() const;

            //! The first and last frame of the file, and the current frame,
            //! for drawing.
            DJV_APP_API std::shared_ptr<ftk::IObservable<std::pair<int64_t, int64_t> > > observeRange() const;
            DJV_APP_API double getRate() const;
            DJV_APP_API std::shared_ptr<ftk::IObservable<int64_t> > observeCurrentFrame() const;
            DJV_APP_API std::shared_ptr<ftk::IObservable<SegmentMark> > observeMark() const;

            //! Mark the start or end at the current frame; with a segment
            //! selected, set its start or end instead.
            DJV_APP_API void markStart();
            DJV_APP_API void markEnd();
            DJV_APP_API void clearMark();

            DJV_APP_API void addTag();
            DJV_APP_API void setTag(int, const Tag&);
            DJV_APP_API void removeTag(int);

            //! Add a segment from the mark, then clear the mark.
            DJV_APP_API void addSegment(int tag);
            DJV_APP_API void setSegment(int, const Segment&);
            DJV_APP_API void removeSegment(int);

            //! Edit or remove the segment with the given ID.
            DJV_APP_API void editSegment(uint64_t id, const std::function<void(Segment&)>&);
            DJV_APP_API void removeSegmentID(uint64_t id);

            //! What the number keys do: add the marked range to the tag, or
            //! with no mark, move the selected segment to it. Returns what
            //! was done, to show.
            DJV_APP_API std::string assign(int tag);

            //! Select the next segment after the current frame, or the
            //! previous one before it.
            DJV_APP_API void step(bool next);

            //! Loop the selected segment, or the one at the current frame.
            //! This is the one thing here that sets the player's in and out
            //! points; turning it off puts them, and the loop mode, back.
            //! Returns false when there is no segment to loop.
            DJV_APP_API bool setLoop(bool);
            DJV_APP_API std::shared_ptr<ftk::IObservable<bool> > observeLoop() const;

            //! Take the tags and segments to another version of the file,
            //! about to be opened, if it has none of its own. They are
            //! saved with the new version when asked.
            DJV_APP_API void carryTo(const ftk::Path&, bool save);

            //! Select a segment, or -1 for none.
            DJV_APP_API void select(int);

            DJV_APP_API bool canUndo() const;
            DJV_APP_API void undo();

            //! The default export path: the file's folder and name plus the
            //! suffix ("_tags.nk"). The exports below write there when given
            //! no path of their own.
            DJV_APP_API std::string getExportPath(const std::string& suffix) const;

            //! Export a Nuke script next to the file; returns its path, or
            //! an error starting with "Error:".
            DJV_APP_API std::string exportNuke(const std::string& path = std::string());

            //! Export a SOLVFX (NatronEngine) Python script next to the
            //! file; returns its path, or an error starting with "Error:".
            DJV_APP_API std::string exportSOLVFX(const std::string& path = std::string());

            //! Export a CMX 3600 EDL next to the file, as cuts (one event
            //! per segment) or as markers (the whole file with a locator
            //! per segment). Returns its path, or an error starting with
            //! "Error:".
            DJV_APP_API std::string exportEDL(bool markers, const std::string& path = std::string());

            //! Export a Final Cut Pro 7 XML (Premiere, Resolve) next to the
            //! file, as cuts or as markers. Returns its path, or an error
            //! starting with "Error:".
            DJV_APP_API std::string exportXML(bool markers, const std::string& path = std::string());

        private:
            void _playerUpdate();
            void _load();
            void _save();
            void _pushUndo();
            void _sort(std::vector<Segment>&) const;
            void _loopUpdate();
            std::filesystem::path _fallbackPath() const;
            void _error(const std::string&);

            FTK_PRIVATE();
        };
    }
}
