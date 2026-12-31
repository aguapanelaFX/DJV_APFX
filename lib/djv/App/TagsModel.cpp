// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the DJV project.

#include <djv/App/TagsModel.h>

#include <djv/App/App.h>

#include <djv/Models/ColorModel.h>

#include <tlRender/Timeline/Player.h>

#include <ftk/Core/Context.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/LogSystem.h>
#include <ftk/Core/Path.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>

namespace djv
{
    namespace app
    {
        namespace
        {
            struct Snapshot
            {
                std::vector<Tag> tags;
                std::vector<Segment> segments;
            };

            std::string forwardSlashes(std::string value)
            {
                std::replace(value.begin(), value.end(), '\\', '/');
                return value;
            }

            //! Names safe for Nuke and SOLVFX script names.
            std::string scriptName(const std::string& value)
            {
                std::string out;
                for (char c : value)
                {
                    out += (std::isalnum(static_cast<unsigned char>(c)) ? c : '_');
                }
                if (out.empty() || std::isdigit(static_cast<unsigned char>(out[0])))
                {
                    out = "s_" + out;
                }
                return out;
            }

            std::string quoteString(const std::string& value)
            {
                std::string out = "\"";
                for (char c : value)
                {
                    if ('\n' == c)
                    {
                        out += "\\n";
                        continue;
                    }
                    if ('"' == c || '\\' == c)
                        out += '\\';
                    out += c;
                }
                return out + "\"";
            }

            //! For a Nuke script, which is Tcl: a bracket or a dollar sign in
            //! a note would otherwise be run when the script is opened.
            std::string nukeQuoted(const std::string& value)
            {
                std::string out;
                for (char c : quoteString(value))
                {
                    if ('[' == c || ']' == c || '$' == c)
                        out += '\\';
                    out += c;
                }
                return out;
            }

            uint8_t to8(float value)
            {
                return static_cast<uint8_t>(std::round(std::clamp(value, 0.F, 1.F) * 255.F));
            }

            std::string hexColor(const ftk::Color4F& c)
            {
                char buf[16];
                std::snprintf(buf, sizeof(buf), "%02x%02x%02x", to8(c.r), to8(c.g), to8(c.b));
                return buf;
            }

            //! Integer timecode base and whether it is NTSC (23.976 etc.).
            std::pair<int, bool> timebase(double rate)
            {
                const int base = std::max(1, static_cast<int>(std::round(rate)));
                const bool ntsc = std::fabs(rate - base) > .001 && std::fabs(rate * 1.001 - base) < .01;
                return std::make_pair(base, ntsc);
            }

            //! Whether the timecode of the file is drop frame, which is only
            //! at 29.97 and 59.94: it is written with a semicolon.
            bool isDropFrame(const ftk::ImageTags& tags, const std::pair<int, bool>& tb)
            {
                if (!tb.second || (tb.first != 30 && tb.first != 60))
                    return false;
                const auto i = tags.find("timecode");
                return i != tags.end() && i->second.find(';') != std::string::npos;
            }

            //! The frame number of 01:00:00:00.
            int64_t hourFrame(int base, bool drop)
            {
                const int64_t d = drop ? base / 15 : 0;
                return 3600LL * base - d * 54;
            }

            //! Timecode from a frame number. Drop frame leaves out the first
            //! frame numbers of every minute but each tenth.
            std::string timecode(int64_t frame, int base, bool drop)
            {
                if (frame < 0)
                    frame = 0;
                if (drop)
                {
                    const int64_t d = base / 15;
                    const int64_t minute = 60LL * base - d;
                    const int64_t ten = 600LL * base - d * 9;
                    const int64_t tens = frame / ten;
                    const int64_t rest = frame % ten;
                    frame += d * 9 * tens;
                    if (rest >= 60LL * base)
                    {
                        frame += d * ((rest - d) / minute);
                    }
                }
                char buf[32];
                std::snprintf(
                    buf, sizeof(buf), drop ? "%02d:%02d:%02d;%02d" : "%02d:%02d:%02d:%02d",
                    static_cast<int>(frame / (3600LL * base)),
                    static_cast<int>((frame / (60LL * base)) % 60),
                    static_cast<int>((frame / base) % 60),
                    static_cast<int>(frame % base));
                return buf;
            }

            std::string xmlEscape(const std::string& value)
            {
                std::string out;
                for (char c : value)
                {
                    switch (c)
                    {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '>': out += "&gt;"; break;
                    case '"': out += "&quot;"; break;
                    default: out += c; break;
                    }
                }
                return out;
            }

            std::string pathURL(const std::string& path)
            {
                std::string out = "file://localhost/";
                std::string p = forwardSlashes(path);
                while (!p.empty() && p[0] == '/')
                {
                    p.erase(0, 1);
                }
                for (unsigned char c : p)
                {
                    if (std::isalnum(c) || c == '/' || c == '.' || c == '-' || c == '_')
                    {
                        out += static_cast<char>(c);
                    }
                    else
                    {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "%%%02x", c);
                        out += buf;
                    }
                }
                return out;
            }

            //! The nearest of the colors a list of names offers.
            std::string nearestName(
                const ftk::Color4F& c,
                const std::vector<std::pair<std::string, ftk::Color4F> >& names)
            {
                std::string out;
                float best = 1e9F;
                for (const auto& n : names)
                {
                    const float d =
                        (c.r - n.second.r) * (c.r - n.second.r) +
                        (c.g - n.second.g) * (c.g - n.second.g) +
                        (c.b - n.second.b) * (c.b - n.second.b);
                    if (d < best)
                    {
                        best = d;
                        out = n.first;
                    }
                }
                return out;
            }

            //! Avid / Resolve locator colors.
            std::string locatorColor(const ftk::Color4F& c)
            {
                return nearestName(c, {
                    { "RED", ftk::Color4F(1.F, 0.F, 0.F) },
                    { "GREEN", ftk::Color4F(0.F, .8F, 0.F) },
                    { "BLUE", ftk::Color4F(0.F, .3F, 1.F) },
                    { "CYAN", ftk::Color4F(0.F, .9F, .9F) },
                    { "MAGENTA", ftk::Color4F(.9F, 0.F, .9F) },
                    { "YELLOW", ftk::Color4F(1.F, .85F, 0.F) },
                    { "WHITE", ftk::Color4F(1.F, 1.F, 1.F) },
                    { "BLACK", ftk::Color4F(0.F, 0.F, 0.F) } });
            }

            //! Premiere label colors.
            std::string premiereLabel(const ftk::Color4F& c)
            {
                return nearestName(c, {
                    { "Violet", ftk::Color4F(.65F, .55F, .85F) },
                    { "Iris", ftk::Color4F(.40F, .55F, .85F) },
                    { "Caribbean", ftk::Color4F(.10F, .75F, .65F) },
                    { "Lavender", ftk::Color4F(.85F, .55F, .85F) },
                    { "Cerulean", ftk::Color4F(.10F, .60F, .85F) },
                    { "Forest", ftk::Color4F(.35F, .65F, .20F) },
                    { "Rose", ftk::Color4F(.90F, .40F, .55F) },
                    { "Mango", ftk::Color4F(.95F, .60F, .15F) },
                    { "Purple", ftk::Color4F(.55F, .25F, .75F) },
                    { "Blue", ftk::Color4F(.20F, .35F, .90F) },
                    { "Teal", ftk::Color4F(.15F, .55F, .55F) },
                    { "Magenta", ftk::Color4F(.85F, .15F, .65F) },
                    { "Tan", ftk::Color4F(.80F, .70F, .55F) },
                    { "Green", ftk::Color4F(.30F, .80F, .30F) },
                    { "Brown", ftk::Color4F(.55F, .35F, .20F) },
                    { "Yellow", ftk::Color4F(.95F, .90F, .25F) } });
            }
        }

        struct TagsModel::Private
        {
            std::weak_ptr<ftk::Context> context;
            std::weak_ptr<App> app;
            std::shared_ptr<tl::Player> player;

            std::shared_ptr<ftk::Observable<std::vector<Tag> > > tags;
            std::shared_ptr<ftk::Observable<std::vector<Segment> > > segments;
            std::shared_ptr<ftk::Observable<int> > selected;
            std::shared_ptr<ftk::Observable<bool> > hasFile;
            std::shared_ptr<ftk::Observable<std::pair<int64_t, int64_t> > > range;
            std::shared_ptr<ftk::Observable<int64_t> > currentFrame;
            std::shared_ptr<ftk::Observable<SegmentMark> > mark;

            std::shared_ptr<ftk::Observable<int> > filter;
            std::shared_ptr<ftk::Observable<bool> > loop;
            std::shared_ptr<ftk::Observable<std::string> > error;

            uint64_t nextID = 1;

            // The segment looped, and what to put back after it.
            std::weak_ptr<tl::Player> loopPlayer;
            OTIO_NS::TimeRange loopRange;
            OTIO_NS::TimeRange loopPrevRange;
            tl::Loop loopPrev = tl::Loop::Loop;

            // Tags on their way to another version of the file.
            struct Carry
            {
                std::string path;
                bool save = false;
                Snapshot data;
            };
            std::optional<Carry> carry;

            std::vector<Snapshot> undo;
            double rate = 24.0;
            ftk::Path path;

            std::shared_ptr<ftk::Observer<std::shared_ptr<tl::Player> > > playerObserver;
            std::shared_ptr<ftk::Observer<OTIO_NS::RationalTime> > currentTimeObserver;
        };

        void TagsModel::_init(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<App>& app)
        {
            FTK_P();
            p.context = context;
            p.app = app;

            std::vector<Tag> tags;
            const auto& colors = getPresetColors();
            const std::vector<std::string> names =
            {
                "Explosion", "Muzzle flash", "Cleanup easy", "Cleanup hard", "Beauty"
            };
            for (size_t i = 0; i < names.size(); ++i)
            {
                tags.push_back({ names[i], colors[i % colors.size()] });
            }
            p.tags = ftk::Observable<std::vector<Tag> >::create(tags);
            p.segments = ftk::Observable<std::vector<Segment> >::create();
            p.selected = ftk::Observable<int>::create(-1);
            p.hasFile = ftk::Observable<bool>::create(false);
            p.range = ftk::Observable<std::pair<int64_t, int64_t> >::create(
                std::make_pair<int64_t, int64_t>(0, 0));
            p.currentFrame = ftk::Observable<int64_t>::create(0);
            p.mark = ftk::Observable<SegmentMark>::create(SegmentMark());
            p.filter = ftk::Observable<int>::create(-1);
            p.loop = ftk::Observable<bool>::create(false);
            p.error = ftk::Observable<std::string>::create();

            p.playerObserver = ftk::Observer<std::shared_ptr<tl::Player> >::create(
                app->observePlayer(),
                [this](const std::shared_ptr<tl::Player>& value)
                {
                    _p->player = value;
                    _playerUpdate();
                });
        }

        TagsModel::TagsModel() :
            _p(new Private)
        {}

        TagsModel::~TagsModel()
        {}

        std::shared_ptr<TagsModel> TagsModel::create(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<App>& app)
        {
            auto out = std::shared_ptr<TagsModel>(new TagsModel);
            out->_init(context, app);
            return out;
        }

        const std::vector<ftk::Color4F>& TagsModel::getPresetColors()
        {
            static const std::vector<ftk::Color4F> colors =
            {
                ftk::Color4F(.89F, .29F, .29F),
                ftk::Color4F(.94F, .62F, .15F),
                ftk::Color4F(.50F, .47F, .87F),
                ftk::Color4F(.84F, .33F, .49F),
                ftk::Color4F(.11F, .62F, .46F),
                ftk::Color4F(.22F, .54F, .87F),
                ftk::Color4F(.39F, .60F, .13F),
                ftk::Color4F(.85F, .35F, .19F),
                ftk::Color4F(.53F, .53F, .50F)
            };
            return colors;
        }

        std::shared_ptr<ftk::IObservable<std::vector<Tag> > > TagsModel::observeTags() const
        {
            return _p->tags;
        }

        std::shared_ptr<ftk::IObservable<std::vector<Segment> > > TagsModel::observeSegments() const
        {
            return _p->segments;
        }

        std::shared_ptr<ftk::IObservable<int> > TagsModel::observeSelected() const
        {
            return _p->selected;
        }

        std::shared_ptr<ftk::IObservable<bool> > TagsModel::observeHasFile() const
        {
            return _p->hasFile;
        }

        std::shared_ptr<ftk::IObservable<std::pair<int64_t, int64_t> > > TagsModel::observeRange() const
        {
            return _p->range;
        }

        double TagsModel::getRate() const
        {
            return _p->rate;
        }

        std::shared_ptr<ftk::IObservable<int64_t> > TagsModel::observeCurrentFrame() const
        {
            return _p->currentFrame;
        }

        std::shared_ptr<ftk::IObservable<SegmentMark> > TagsModel::observeMark() const
        {
            return _p->mark;
        }

        std::shared_ptr<ftk::IObservable<int> > TagsModel::observeFilter() const
        {
            return _p->filter;
        }

        void TagsModel::setFilter(int value)
        {
            FTK_P();
            p.filter->setIfChanged(
                value >= 0 && value < static_cast<int>(p.tags->get().size()) ? value : -1);
        }

        std::shared_ptr<ftk::IObservable<bool> > TagsModel::observeLoop() const
        {
            return _p->loop;
        }

        std::shared_ptr<ftk::IObservable<std::string> > TagsModel::observeError() const
        {
            return _p->error;
        }

        void TagsModel::markStart()
        {
            FTK_P();
            if (!p.player)
                return;
            const int64_t frame = p.currentFrame->get();
            const int selected = p.selected->get();
            auto segments = p.segments->get();
            if (selected >= 0 && selected < static_cast<int>(segments.size()))
            {
                // Edit the selected segment.
                Segment segment = segments[selected];
                segment.start = frame;
                if (segment.end < segment.start)
                    segment.end = segment.start;
                setSegment(selected, segment);
                return;
            }
            SegmentMark mark = p.mark->get();
            mark.hasStart = true;
            mark.start = frame;
            if (!mark.hasEnd || mark.end < mark.start)
            {
                mark.end = mark.start;
            }
            p.mark->setIfChanged(mark);
        }

        void TagsModel::markEnd()
        {
            FTK_P();
            if (!p.player)
                return;
            const int64_t frame = p.currentFrame->get();
            const int selected = p.selected->get();
            auto segments = p.segments->get();
            if (selected >= 0 && selected < static_cast<int>(segments.size()))
            {
                Segment segment = segments[selected];
                segment.end = frame;
                if (segment.start > segment.end)
                    segment.start = segment.end;
                setSegment(selected, segment);
                return;
            }
            SegmentMark mark = p.mark->get();
            mark.hasEnd = true;
            mark.end = frame;
            if (!mark.hasStart || mark.start > mark.end)
            {
                mark.hasStart = true;
                mark.start = mark.end;
            }
            p.mark->setIfChanged(mark);
        }

        void TagsModel::clearMark()
        {
            _p->mark->setIfChanged(SegmentMark());
        }

        void TagsModel::addTag()
        {
            FTK_P();
            _pushUndo();
            auto tags = p.tags->get();
            const auto& colors = getPresetColors();
            Tag tag;
            tag.name = ftk::Format("Tag {0}").arg(static_cast<int>(tags.size() + 1)).str();
            tag.color = colors[tags.size() % colors.size()];
            tags.push_back(tag);
            p.tags->setIfChanged(tags);
            _save();
        }

        void TagsModel::setTag(int index, const Tag& value)
        {
            FTK_P();
            auto tags = p.tags->get();
            if (index < 0 || index >= static_cast<int>(tags.size()) || tags[index] == value)
                return;
            _pushUndo();
            tags[index] = value;
            p.tags->setIfChanged(tags);
            _save();
        }

        void TagsModel::removeTag(int index)
        {
            FTK_P();
            auto tags = p.tags->get();
            if (index < 0 || index >= static_cast<int>(tags.size()))
                return;
            _pushUndo();
            tags.erase(tags.begin() + index);
            std::vector<Segment> segments;
            for (auto segment : p.segments->get())
            {
                if (segment.tag == index)
                    continue;
                if (segment.tag > index)
                    --segment.tag;
                segments.push_back(segment);
            }
            setLoop(false);
            p.selected->setIfChanged(-1);
            p.filter->setIfChanged(-1);
            p.tags->setIfChanged(tags);
            p.segments->setIfChanged(segments);
            _save();
        }

        void TagsModel::addSegment(int tag)
        {
            FTK_P();
            const SegmentMark mark = p.mark->get();
            if (!p.player || !mark.hasStart || tag < 0 || tag >= static_cast<int>(p.tags->get().size()))
                return;
            _pushUndo();
            auto segments = p.segments->get();
            // Names go up in tens, like shot numbers, and are not reused.
            int number = 10;
            for (const auto& segment : segments)
            {
                int n = 0;
                if (std::sscanf(segment.name.c_str(), "sh%d", &n) == 1)
                {
                    number = std::max(number, n + 10);
                }
            }
            Segment segment;
            segment.name = ftk::Format("sh{0}").arg(number, 3, '0').str();
            segment.tag = tag;
            segment.start = mark.start;
            segment.end = mark.hasEnd ? mark.end : mark.start;
            segment.id = p.nextID++;
            segments.push_back(segment);
            _sort(segments);
            setLoop(false);
            p.selected->setIfChanged(-1);
            p.segments->setIfChanged(segments);
            clearMark();
            _save();
        }

        void TagsModel::setSegment(int index, const Segment& value)
        {
            FTK_P();
            auto segments = p.segments->get();
            if (index < 0 || index >= static_cast<int>(segments.size()) || segments[index] == value)
                return;
            _pushUndo();
            Segment segment = value;
            if (segment.end < segment.start)
            {
                std::swap(segment.start, segment.end);
            }
            segment.id = segments[index].id;
            // In order by start, which is the order of the cuts in the EDL
            // and XML. The selection stays with its segment.
            const int selected = p.selected->get();
            const uint64_t selectedID = selected >= 0 && selected < static_cast<int>(segments.size()) ?
                segments[selected].id :
                0;
            segments[index] = segment;
            _sort(segments);
            p.segments->setIfChanged(segments);
            for (size_t i = 0; i < segments.size(); ++i)
            {
                if (selectedID != 0 && segments[i].id == selectedID)
                {
                    p.selected->setIfChanged(static_cast<int>(i));
                }
            }
            _loopUpdate();
            _save();
        }

        void TagsModel::removeSegment(int index)
        {
            FTK_P();
            auto segments = p.segments->get();
            if (index < 0 || index >= static_cast<int>(segments.size()))
                return;
            _pushUndo();
            segments.erase(segments.begin() + index);
            if (index == p.selected->get())
            {
                setLoop(false);
                p.selected->setIfChanged(-1);
            }
            else if (index < p.selected->get())
            {
                p.selected->setIfChanged(p.selected->get() - 1);
            }
            p.segments->setIfChanged(segments);
            _save();
        }

        void TagsModel::editSegment(uint64_t id, const std::function<void(Segment&)>& func)
        {
            const auto segments = _p->segments->get();
            for (size_t i = 0; i < segments.size(); ++i)
            {
                if (segments[i].id == id)
                {
                    Segment segment = segments[i];
                    func(segment);
                    setSegment(static_cast<int>(i), segment);
                    break;
                }
            }
        }

        void TagsModel::removeSegmentID(uint64_t id)
        {
            const auto segments = _p->segments->get();
            for (size_t i = 0; i < segments.size(); ++i)
            {
                if (segments[i].id == id)
                {
                    removeSegment(static_cast<int>(i));
                    break;
                }
            }
        }

        std::string TagsModel::assign(int tag)
        {
            FTK_P();
            const auto tags = p.tags->get();
            if (!p.player)
                return std::string();
            if (tag < 0 || tag >= static_cast<int>(tags.size()))
                return ftk::Format("There is no tag {0}.").arg(tag + 1).str();
            const SegmentMark mark = p.mark->get();
            if (mark.hasStart)
            {
                addSegment(tag);
                return ftk::Format("{0}: {1} - {2}").
                    arg(tags[tag].name).
                    arg(std::to_string(mark.start)).
                    arg(std::to_string(mark.hasEnd ? mark.end : mark.start)).str();
            }
            const int selected = p.selected->get();
            const auto segments = p.segments->get();
            if (selected >= 0 && selected < static_cast<int>(segments.size()))
            {
                Segment segment = segments[selected];
                segment.tag = tag;
                setSegment(selected, segment);
                return ftk::Format("{0} is now {1}").arg(segment.name).arg(tags[tag].name).str();
            }
            return "Mark a range with [ and ] first.";
        }

        void TagsModel::step(bool next)
        {
            FTK_P();
            const auto segments = p.segments->get();
            const int filter = p.filter->get();
            // From the selected segment while the playhead is in it, so two
            // that start on the same frame are both reached.
            const int64_t frame = p.currentFrame->get();
            const int selected = p.selected->get();
            const bool fromSelected =
                selected >= 0 &&
                selected < static_cast<int>(segments.size()) &&
                frame >= segments[selected].start &&
                frame <= segments[selected].end;
            int out = -1;
            for (int i = 0; i < static_cast<int>(segments.size()); ++i)
            {
                if (filter >= 0 && segments[i].tag != filter)
                    continue;
                if (next)
                {
                    if (fromSelected ? i > selected : segments[i].start > frame)
                    {
                        out = i;
                        break;
                    }
                }
                else if (fromSelected ? i < selected : segments[i].start < frame)
                {
                    out = i;
                }
            }
            if (out >= 0)
            {
                select(out);
            }
        }

        bool TagsModel::setLoop(bool value)
        {
            FTK_P();
            if (!value)
            {
                if (p.loop->get())
                {
                    auto player = p.loopPlayer.lock();
                    // Unless they were changed since, by hand.
                    if (player && player->getInOutRange() == p.loopRange)
                    {
                        player->setInOutRange(p.loopPrevRange);
                        player->setLoop(p.loopPrev);
                    }
                    p.loopPlayer.reset();
                    p.loop->setIfChanged(false);
                }
                return true;
            }
            if (p.loop->get())
                return true;
            if (!p.player)
                return false;
            const auto segments = p.segments->get();
            int index = p.selected->get();
            if (index < 0 || index >= static_cast<int>(segments.size()))
            {
                index = -1;
                const int64_t frame = p.currentFrame->get();
                const int filter = p.filter->get();
                for (size_t i = 0; i < segments.size(); ++i)
                {
                    if ((filter < 0 || segments[i].tag == filter) &&
                        frame >= segments[i].start &&
                        frame <= segments[i].end)
                    {
                        index = static_cast<int>(i);
                    }
                }
            }
            if (index < 0)
                return false;
            p.selected->setIfChanged(index);
            p.loopPlayer = p.player;
            p.loopPrevRange = p.player->getInOutRange();
            p.loopPrev = p.player->getLoop();
            p.loopRange = p.loopPrevRange;
            p.loop->setIfChanged(true);
            _loopUpdate();
            p.player->setLoop(tl::Loop::Loop);
            p.player->seek(p.loopRange.start_time());
            if (tl::Playback::Stop == p.player->getPlayback())
            {
                p.player->forward();
            }
            return true;
        }

        void TagsModel::_loopUpdate()
        {
            FTK_P();
            if (!p.loop->get())
                return;
            const auto& segments = p.segments->get();
            const int selected = p.selected->get();
            auto player = p.loopPlayer.lock();
            if (!player || selected < 0 || selected >= static_cast<int>(segments.size()))
            {
                setLoop(false);
                return;
            }
            const auto range = p.range->get();
            const int64_t start = std::clamp(segments[selected].start, range.first, range.second);
            const int64_t end = std::clamp(segments[selected].end, start, range.second);
            player->setInOutRange(OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                OTIO_NS::RationalTime(static_cast<double>(start), p.rate),
                OTIO_NS::RationalTime(static_cast<double>(end), p.rate)));
            p.loopRange = player->getInOutRange();
        }

        void TagsModel::carryTo(const ftk::Path& path, bool save)
        {
            FTK_P();
            p.carry.reset();
            if (!p.segments->get().empty())
            {
                p.carry = Private::Carry{ path.get(), save, { p.tags->get(), p.segments->get() } };
            }
        }

        void TagsModel::select(int index)
        {
            FTK_P();
            const auto& segments = p.segments->get();
            if (index >= static_cast<int>(segments.size()))
            {
                index = -1;
            }
            p.selected->setIfChanged(index);
            _loopUpdate();
            if (!p.player)
                return;
            if (index >= 0)
            {
                // Jump to it; the player's in and out points stay as they
                // are, so playback is not limited to the segment unless it
                // is being looped.
                p.player->seek(OTIO_NS::RationalTime(segments[index].start, p.rate));
            }
        }

        bool TagsModel::canUndo() const
        {
            return !_p->undo.empty();
        }

        void TagsModel::undo()
        {
            FTK_P();
            if (p.undo.empty())
                return;
            const Snapshot snapshot = p.undo.back();
            p.undo.pop_back();
            setLoop(false);
            p.selected->setIfChanged(-1);
            p.filter->setIfChanged(-1);
            p.tags->setIfChanged(snapshot.tags);
            p.segments->setIfChanged(snapshot.segments);
            _save();
        }

        void TagsModel::_playerUpdate()
        {
            FTK_P();
            setLoop(false);
            p.undo.clear();
            p.selected->setIfChanged(-1);
            p.filter->setIfChanged(-1);
            p.error->setIfChanged(std::string());
            p.mark->setIfChanged(SegmentMark());
            if (p.player)
            {
                p.path = p.player->getPath();
                const OTIO_NS::TimeRange& timeRange = p.player->getTimeRange();
                p.rate = timeRange.duration().rate();
                p.range->setIfChanged(std::make_pair(
                    static_cast<int64_t>(timeRange.start_time().value()),
                    static_cast<int64_t>(timeRange.end_time_inclusive().value())));
                p.hasFile->setIfChanged(true);
                _load();

                p.currentTimeObserver = ftk::Observer<OTIO_NS::RationalTime>::create(
                    p.player->observeCurrentTime(),
                    [this](const OTIO_NS::RationalTime& value)
                    {
                        _p->currentFrame->setIfChanged(
                            static_cast<int64_t>(std::floor(value.rescaled_to(_p->rate).value())));
                    });
            }
            else
            {
                p.path = ftk::Path();
                p.currentTimeObserver.reset();
                p.hasFile->setIfChanged(false);
                p.segments->setIfChanged(std::vector<Segment>());
            }
        }

        namespace
        {
            std::filesystem::path sidecarPath(const ftk::Path& path)
            {
                std::string out;
                if (path.isSeq())
                {
                    out = path.getDir() + path.getBase();
                    if (!out.empty() && (out.back() == '.' || out.back() == '_'))
                    {
                        out.pop_back();
                    }
                    out += path.getExt() + ".tags.json";
                }
                else
                {
                    out = path.get() + ".tags.json";
                }
                return ftk::toFileSystem(out);
            }

            //! Add the extension when the name chosen has none of its own.
            std::string withExt(const std::string& path, const std::string& ext)
            {
                if (path.size() >= ext.size())
                {
                    std::string tail = path.substr(path.size() - ext.size());
                    for (auto& c : tail)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (tail == ext)
                        return path;
                }
                return path + ext;
            }

            //! The file's name without the frame number or extension, for
            //! naming exports.
            std::string exportBase(const ftk::Path& path)
            {
                std::string base = path.getBase();
                if (!path.isSeq())
                {
                    // Not a frame number: the version, in "shot_v001.mov".
                    base += path.getNum();
                }
                while (!base.empty() && (base.back() == '.' || base.back() == '_'))
                {
                    base.pop_back();
                }
                return path.getDir() + base;
            }
        }

        std::filesystem::path TagsModel::_fallbackPath() const
        {
            // Where the tags go when the media's folder cannot be written,
            // a camera card or a client's drive: beside the settings, named
            // for the file and where it is.
            FTK_P();
            auto app = p.app.lock();
            if (!app || app->getSettingsPath().empty())
                return std::filesystem::path();
            const std::filesystem::path sidecar = sidecarPath(p.path);
            uint64_t hash = 14695981039346656037ULL;
            for (unsigned char c : forwardSlashes(ftk::fromFileSystem(sidecar)))
            {
                hash = (hash ^ c) * 1099511628211ULL;
            }
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%016llx_", static_cast<unsigned long long>(hash));
            return app->getSettingsPath().parent_path() / "tags" /
                ftk::toFileSystem(buf + ftk::fromFileSystem(sidecar.filename()));
        }

        void TagsModel::_error(const std::string& value)
        {
            FTK_P();
            if (!value.empty())
            {
                if (auto context = p.context.lock())
                {
                    context->getLogSystem()->print(
                        "djv::app::TagsModel",
                        value,
                        ftk::LogType::Error);
                }
            }
            p.error->setIfChanged(value);
        }

        void TagsModel::_load()
        {
            FTK_P();
            std::vector<Segment> segments;

            // Beside the media, or in the settings when that could not be
            // written; the newer when there are both.
            std::error_code ec;
            std::filesystem::path path = sidecarPath(p.path);
            const std::filesystem::path fallback = _fallbackPath();
            if (!fallback.empty() && std::filesystem::exists(fallback, ec))
            {
                std::error_code ec2;
                const auto a = std::filesystem::last_write_time(path, ec2);
                const auto b = std::filesystem::last_write_time(fallback, ec);
                if (ec2 || (!ec && b > a))
                {
                    path = fallback;
                }
            }

            bool found = false;
            bool damaged = false;
            std::string what;
            {
                std::ifstream file(path);
                if (file.is_open())
                {
                    found = true;
                    try
                    {
                        nlohmann::json json;
                        file >> json;
                        std::vector<Tag> tags;
                        for (const auto& j : json.at("tags"))
                        {
                            Tag tag;
                            tag.name = j.at("name").get<std::string>();
                            const auto c = j.at("color");
                            tag.color = ftk::Color4F(c.at(0).get<float>(), c.at(1).get<float>(), c.at(2).get<float>());
                            tags.push_back(tag);
                        }
                        for (const auto& j : json.at("segments"))
                        {
                            Segment segment;
                            segment.name = j.at("name").get<std::string>();
                            segment.tag = j.at("tag").get<int>();
                            segment.start = j.at("start").get<int64_t>();
                            segment.end = j.at("end").get<int64_t>();
                            segment.note = j.value("note", std::string());
                            segment.id = p.nextID++;
                            segments.push_back(segment);
                        }
                        if (!tags.empty())
                        {
                            p.tags->setIfChanged(tags);
                        }
                    }
                    catch (const std::exception& e)
                    {
                        damaged = true;
                        what = e.what();
                        segments.clear();
                    }
                }
            }
            if (damaged)
            {
                // Put aside, not left to be written over by the next edit.
                std::filesystem::path aside = path;
                aside += ".damaged";
                std::filesystem::rename(path, aside, ec);
                _error(ftk::Format("Cannot read the tags; the file is kept as {0} ({1})").
                    arg(ftk::fromFileSystem((ec ? path : aside).filename())).
                    arg(what));
            }

            // From the version before, if this one has none of its own.
            bool save = false;
            if (p.carry.has_value())
            {
                if (!found && p.carry->path == p.path.get())
                {
                    p.tags->setIfChanged(p.carry->data.tags);
                    segments = p.carry->data.segments;
                    save = p.carry->save;
                }
                p.carry.reset();
            }

            // The tags carry over to a file that has none of its own, so
            // they are set up once per job.
            _sort(segments);
            p.segments->setIfChanged(segments);
            if (save)
            {
                _save();
            }
        }

        void TagsModel::_save()
        {
            FTK_P();
            if (p.path.isEmpty())
                return;
            std::string text;
            try
            {
                nlohmann::json json;
                json["tags"] = nlohmann::json::array();
                for (const auto& tag : p.tags->get())
                {
                    json["tags"].push_back({
                        { "name", tag.name },
                        { "color", { tag.color.r, tag.color.g, tag.color.b } } });
                }
                json["segments"] = nlohmann::json::array();
                for (const auto& segment : p.segments->get())
                {
                    json["segments"].push_back({
                        { "name", segment.name },
                        { "tag", segment.tag },
                        { "start", segment.start },
                        { "end", segment.end },
                        { "note", segment.note } });
                }
                text = json.dump(2);
            }
            catch (const std::exception& e)
            {
                _error(ftk::Format("Cannot save the tags: {0}").arg(e.what()));
                return;
            }
            // Written whole beside the file and then swapped in, so what is
            // there is never half a file.
            auto write = [&text](const std::filesystem::path& path)
            {
                std::filesystem::path tmp = path;
                tmp += ".tmp";
                std::error_code ec;
                {
                    std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
                    file << text;
                    file.close();
                    if (file.fail())
                    {
                        std::filesystem::remove(tmp, ec);
                        return false;
                    }
                }
                std::filesystem::rename(tmp, path, ec);
                if (ec)
                {
                    std::error_code ec2;
                    std::filesystem::remove(tmp, ec2);
                    return false;
                }
                return true;
            };
            const std::filesystem::path fallback = _fallbackPath();
            std::error_code ec;
            if (write(sidecarPath(p.path)))
            {
                if (!fallback.empty())
                {
                    std::filesystem::remove(fallback, ec);
                }
                _error(std::string());
                return;
            }
            if (!fallback.empty())
            {
                std::filesystem::create_directories(fallback.parent_path(), ec);
                if (write(fallback))
                {
                    const std::string message =
                        "The media folder is read-only: the tags are saved in the DJV settings folder.";
                    if (p.error->get() != message)
                    {
                        _error(message);
                    }
                    return;
                }
            }
            _error("Cannot save the tags: neither the media folder nor the settings folder can be written.");
        }

        void TagsModel::_pushUndo()
        {
            FTK_P();
            p.undo.push_back({ p.tags->get(), p.segments->get() });
            if (p.undo.size() > 100)
            {
                p.undo.erase(p.undo.begin());
            }
        }

        void TagsModel::_sort(std::vector<Segment>& segments) const
        {
            std::stable_sort(
                segments.begin(),
                segments.end(),
                [](const Segment& a, const Segment& b)
                {
                    return a.start < b.start;
                });
        }

        std::string TagsModel::getExportPath(const std::string& suffix) const
        {
            FTK_P();
            return p.path.isEmpty() ? std::string() : exportBase(p.path) + suffix;
        }

        std::string TagsModel::exportNuke(const std::string& path)
        {
            FTK_P();
            if (p.path.isEmpty())
                return "Error: no file is open.";
            const auto& tags = p.tags->get();
            const auto& segments = p.segments->get();
            const auto range = p.range->get();

            // Movies start at frame 1 in Nuke; image sequences keep their
            // own frame numbers.
            const bool seq = p.path.isSeq();
            const int64_t offset = seq ? 0 : 1 - range.first;
            std::string file;
            if (seq)
            {
                const int pad = p.path.getPad();
                file = p.path.getDir() + p.path.getBase() +
                    (pad > 0 ? ftk::Format("%0{0}d").arg(pad).str() : std::string("%d")) +
                    p.path.getExt();
            }
            else
            {
                file = p.path.get();
            }
            file = forwardSlashes(file);
            const int64_t first = range.first + offset;
            const int64_t last = range.second + offset;
            const std::string outPath = withExt(path.empty() ? exportBase(p.path) + "_tags.nk" : path, ".nk");

            // The input color space of the file here.
            std::string colorSpace;
            if (auto app = p.app.lock())
            {
                auto colorModel = app->getColorModel();
                const auto& options = colorModel->getOCIOOptions();
                if (options.enabled)
                {
                    colorSpace = colorModel->resolveLayerInput(
                        p.path.get(),
                        p.player ? p.player->getIOInfo().tags : ftk::ImageTags());
                    if (colorSpace.empty())
                    {
                        colorSpace = options.input;
                    }
                }
            }

            std::stringstream ss;
            ss << "#! Nuke script written by DJV_APFX\n";
            ss << "version 13.0\n";
            ss << "Root {\n inputs 0\n name " << nukeQuoted(forwardSlashes(outPath)) << "\n";
            ss << " first_frame " << first << "\n last_frame " << last << "\n";
            ss << " fps " << p.rate << "\n}\n";

            const int step = 300;
            for (size_t i = 0; i < segments.size(); ++i)
            {
                const Segment& s = segments[i];
                const Tag tag = s.tag >= 0 && s.tag < static_cast<int>(tags.size()) ? tags[s.tag] : Tag();
                ss << "BackdropNode {\n inputs 0\n name " << scriptName(s.name + "_bd") << "\n";
                ss << " tile_color 0x" << hexColor(tag.color) << "ff\n";
                ss << " label " << nukeQuoted(s.name + "\n" + tag.name + "\n" +
                    std::to_string(s.start + offset) + "-" + std::to_string(s.end + offset)) << "\n";
                ss << " note_font_size 30\n";
                ss << " xpos " << (static_cast<int>(i) * step - 60) << "\n ypos 120\n";
                ss << " bdwidth 240\n bdheight 260\n}\n";
            }
            for (size_t i = 0; i < segments.size(); ++i)
            {
                const Segment& s = segments[i];
                if (s.note.empty())
                    continue;
                ss << "StickyNote {\n inputs 0\n name " << scriptName(s.name + "_note") << "\n";
                ss << " label " << nukeQuoted(s.note) << "\n";
                ss << " note_font_size 14\n";
                ss << " xpos " << (static_cast<int>(i) * step - 50) << "\n ypos 330\n}\n";
            }
            ss << "Read {\n inputs 0\n file " << nukeQuoted(file) << "\n";
            ss << " first " << first << "\n last " << last << "\n";
            ss << " origfirst " << first << "\n origlast " << last << "\n origset true\n";
            if (!colorSpace.empty())
            {
                // Named in the label, and set when the script is opened if
                // Nuke's own color configuration has it; a name it does not
                // have would be an error on the node. Then the script takes
                // itself off, so a color space chosen later stays.
                ss << " label " << nukeQuoted(colorSpace) << "\n";
                ss << " onCreate " << nukeQuoted(
                    "n = nuke.thisNode()\n"
                    "try:\n"
                    "    n['onCreate'].setValue('')\n"
                    "    c = " + quoteString(colorSpace) + "\n"
                    "    for v in n['colorspace'].values():\n"
                    "        v = v.split('\\t')[0]\n"
                    "        if v == c or v.endswith((' - ' + c, '/' + c)):\n"
                    "            n['colorspace'].setValue(v)\n"
                    "            break\n"
                    "except Exception:\n"
                    "    pass\n") << "\n";
            }
            ss << " name MainFootage\n xpos 0\n ypos -200\n}\n";
            ss << "Dot {\n name Dot_main\n xpos 34\n ypos -80\n}\n";
            ss << "set N_main [stack 0]\n";
            for (size_t i = 0; i < segments.size(); ++i)
            {
                const Segment& s = segments[i];
                if (i > 0)
                {
                    ss << "push $N_main\n";
                }
                ss << "FrameRange {\n first_frame " << (s.start + offset) << "\n";
                ss << " last_frame " << (s.end + offset) << "\n";
                ss << " time \"\"\n";
                ss << " name " << scriptName(s.name) << "\n";
                ss << " xpos " << (static_cast<int>(i) * step) << "\n ypos 260\n}\n";
            }

            std::ofstream out(ftk::toFileSystem(outPath));
            if (!out.is_open())
                return "Error: cannot write " + outPath;
            out << ss.str();
            return outPath;
        }

        std::string TagsModel::exportSOLVFX(const std::string& path)
        {
            FTK_P();
            if (p.path.isEmpty())
                return "Error: no file is open.";
            const auto& tags = p.tags->get();
            const auto& segments = p.segments->get();
            const auto range = p.range->get();

            const bool seq = p.path.isSeq();
            const int64_t offset = seq ? 0 : 1 - range.first;
            std::string file;
            if (seq)
            {
                const int pad = std::max(1, p.path.getPad());
                file = p.path.getDir() + p.path.getBase() + std::string(pad, '#') + p.path.getExt();
            }
            else
            {
                file = p.path.get();
            }
            file = forwardSlashes(file);
            const std::string base = exportBase(p.path);
            const std::string pyPath = withExt(path.empty() ? base + "_solvfx.py" : path, ".py");
            // The project is saved next to the script, with the same name.
            const std::string solvPath = forwardSlashes(pyPath.substr(0, pyPath.size() - 3) + ".solv");

            std::stringstream ss;
            ss << "# SOLVFX project from DJV_APFX tags.\n";
            ss << "# Background: SOLVFXRenderer.exe -t \"" << forwardSlashes(pyPath) << "\"\n";
            ss << "# Open in the GUI: SOLVFX.exe -l \"" << forwardSlashes(pyPath) << "\"\n";
            ss << "import NatronEngine\n\n";
            ss << "MOV = " << quoteString(file) << "\n";
            ss << "OUT = " << quoteString(solvPath) << "\n";
            ss << "FIRST = " << (range.first + offset) << "\n";
            ss << "LAST = " << (range.second + offset) << "\n";
            ss << "FPS = " << p.rate << "\n";
            ss << "ANCHOR_LABEL = \"main footage\"\n";
            ss << "STEP = 300\n\n";
            ss << "SHOTS = [  # (script name, label, first, last, (r, g, b), note)\n";
            for (const auto& s : segments)
            {
                const Tag tag = s.tag >= 0 && s.tag < static_cast<int>(tags.size()) ? tags[s.tag] : Tag();
                ss << "    (" << quoteString(scriptName(s.name)) << ", "
                    << quoteString(s.name + " - " + tag.name) << ", "
                    << (s.start + offset) << ", " << (s.end + offset) << ", ("
                    << tag.color.r << ", " << tag.color.g << ", " << tag.color.b << "), "
                    << quoteString(s.note) << "),\n";
            }
            ss << "]\n\n";
            ss << R"PY(def backdrop_label(text, size=30):
    # SOLVFX parses the font from this exact tag: keep size, color AND face
    return ('<b><font size="%d" color="#e8e8e8" face="Source Sans 3">%s</font></b>'
            % (size, text))

app.getProjectParam("frameRange").setValue(FIRST, 0)
app.getProjectParam("frameRange").setValue(LAST, 1)
app.getProjectParam("frameRate").setValue(FPS)

read = app.createReader(MOV)
read.setScriptName("MainFootage")
read.setPosition(0, 0)

dot = app.createNode("fr.inria.built-in.Dot")
dot.connectInput(0, read)
dot.setPosition(40, 150)

anchor = app.createNode("com.aguapanelafx.solvfx.Anchor")
anchor.setScriptName("main_footage")
anchor.setLabel(ANCHOR_LABEL)
anchor.connectInput(0, dot)
anchor.setPosition(0, 230)

for i, (name, label, first, last, color, note) in enumerate(SHOTS):
    x = i * STEP
    stamp = app.createNode("com.aguapanelafx.solvfx.Stamp")
    stamp.setScriptName(name + "_stamp")
    stamp.setLabel(ANCHOR_LABEL)
    stamp.connectInput(0, anchor)
    stamp.setPosition(x, 520)

    fr = app.createNode("net.sf.openfx.FrameRange")
    fr.setScriptName(name + "_range")
    fr.connectInput(0, stamp)
    fr.getParam("frameRange").setValue(first, 0)
    fr.getParam("frameRange").setValue(last, 1)
    fr.setPosition(x, 640)

    bd = app.createNode("fr.inria.built-in.BackDrop")
    bd.setScriptName(name + "_bd")
    bd.getParam("Label").setValue(backdrop_label(label))
    bd.setColor(color[0], color[1], color[2])
    bd.setPosition(x - 50, 440)
    bd.setSize(240, 300)

    # The note: no sticky notes in SOLVFX yet, so a small backdrop below.
    if note:
        nbd = app.createNode("fr.inria.built-in.BackDrop")
        nbd.setScriptName(name + "_note")
        nbd.getParam("Label").setValue(backdrop_label(note, 5))
        nbd.setColor(0.25, 0.25, 0.25)
        nbd.setPosition(x - 50, 760)
        nbd.setSize(240, 80)

app.saveProjectAs(OUT)
try:
    if NatronEngine.natron.isBackground():
        quit()
except Exception:
    pass
)PY";

            std::ofstream out(ftk::toFileSystem(pyPath));
            if (!out.is_open())
                return "Error: cannot write " + pyPath;
            out << ss.str();
            return pyPath;
        }

        std::string TagsModel::exportEDL(bool markers, const std::string& path)
        {
            FTK_P();
            if (p.path.isEmpty())
                return "Error: no file is open.";
            const auto& tags = p.tags->get();
            const auto& segments = p.segments->get();
            const auto range = p.range->get();
            const auto tb = timebase(p.rate);
            const int base = tb.first;
            const bool drop = p.player && isDropFrame(p.player->getIOInfo().tags, tb);
            // DJV numbers a movie's frames from its embedded timecode, so
            // the frames are the source timecode as they are. The markers
            // sequence starts at the source timecode too, so it lines up
            // with the editor's cut; one without timecode at 01:00:00:00.
            const int64_t recStart = markers && range.first > 0 ? range.first : hourFrame(base, drop);
            const std::string clipName = p.path.getFileName();
            const std::string outPath = withExt(path.empty() ? exportBase(p.path) + (markers ? "_markers.edl" : "_cuts.edl") : path, ".edl");

            auto tagOf = [&tags](const Segment& s)
            {
                return s.tag >= 0 && s.tag < static_cast<int>(tags.size()) ? tags[s.tag] : Tag();
            };

            std::stringstream ss;
            ss << "TITLE: " << ftk::Path(outPath).getBase() << "\r\n";
            ss << (drop ? "FCM: DROP FRAME\r\n\r\n" : "FCM: NON-DROP FRAME\r\n\r\n");
            char buf[256];
            if (markers)
            {
                const int64_t duration = range.second - range.first + 1;
                std::snprintf(buf, sizeof(buf), "%03d  AX       V     C        %s %s %s %s\r\n",
                    1,
                    timecode(range.first, base, drop).c_str(),
                    timecode(range.first + duration, base, drop).c_str(),
                    timecode(recStart, base, drop).c_str(),
                    timecode(recStart + duration, base, drop).c_str());
                ss << buf;
                ss << "* FROM CLIP NAME: " << clipName << "\r\n";
                for (const auto& s : segments)
                {
                    const Tag tag = tagOf(s);
                    ss << "* LOC: " << timecode(recStart + s.start - range.first, base, drop) << " "
                        << locatorColor(tag.color) << "  " << s.name << " " << tag.name << " ("
                        << (s.end - s.start + 1) << " frames)";
                    if (!s.note.empty())
                    {
                        std::string note = s.note;
                        std::replace(note.begin(), note.end(), '\n', ' ');
                        ss << " - " << note;
                    }
                    ss << "\r\n";
                }
            }
            else
            {
                int64_t rec = recStart;
                int event = 1;
                for (const auto& s : segments)
                {
                    const Tag tag = tagOf(s);
                    const int64_t in = s.start;
                    const int64_t out = s.end + 1;
                    std::snprintf(buf, sizeof(buf), "%03d  AX       V     C        %s %s %s %s\r\n",
                        event++,
                        timecode(in, base, drop).c_str(),
                        timecode(out, base, drop).c_str(),
                        timecode(rec, base, drop).c_str(),
                        timecode(rec + out - in, base, drop).c_str());
                    ss << buf;
                    ss << "* FROM CLIP NAME: " << clipName << "\r\n";
                    ss << "* COMMENT: " << s.name << " " << tag.name << "\r\n";
                    if (!s.note.empty())
                    {
                        std::string note = s.note;
                        std::replace(note.begin(), note.end(), '\n', ' ');
                        ss << "* NOTE: " << note << "\r\n";
                    }
                    ss << "\r\n";
                    rec += out - in;
                }
            }

            std::ofstream file(ftk::toFileSystem(outPath), std::ios::binary);
            if (!file.is_open())
                return "Error: cannot write " + outPath;
            file << ss.str();
            return outPath;
        }

        std::string TagsModel::exportXML(bool markers, const std::string& path)
        {
            FTK_P();
            if (p.path.isEmpty())
                return "Error: no file is open.";
            const auto& tags = p.tags->get();
            const auto& segments = p.segments->get();
            const auto range = p.range->get();
            const auto tb = timebase(p.rate);
            const tl::IOInfo info = p.player ? p.player->getIOInfo() : tl::IOInfo();
            const bool drop = isDropFrame(info.tags, tb);
            const std::string display = drop ? "DF" : "NDF";
            // The editor's sound: a mono track for each of the first two
            // channels, linked to the picture.
            const int channels = static_cast<int>(info.audio.channelCount);
            const int audioTracks = std::min(channels, 2);
            const ftk::Size2I size = !info.video.empty() ? info.video.front().size : ftk::Size2I();
            std::stringstream videoFormat;
            if (size.w > 0 && size.h > 0)
            {
                videoFormat << "<samplecharacteristics><rate><timebase>" << tb.first << "</timebase><ntsc>"
                    << (tb.second ? "TRUE" : "FALSE") << "</ntsc></rate><width>" << size.w
                    << "</width><height>" << size.h
                    << "</height><pixelaspectratio>square</pixelaspectratio></samplecharacteristics>";
            }
            const int64_t duration = range.second - range.first + 1;
            const std::string clipName = p.path.getFileName();
            const std::string outPath = withExt(path.empty() ? exportBase(p.path) + (markers ? "_markers.xml" : "_cuts.xml") : path, ".xml");
            const std::string seqName = ftk::Path(outPath).getBase();

            auto tagOf = [&tags](const Segment& s)
            {
                return s.tag >= 0 && s.tag < static_cast<int>(tags.size()) ? tags[s.tag] : Tag();
            };
            std::stringstream rate;
            rate << "<rate><timebase>" << tb.first << "</timebase><ntsc>"
                << (tb.second ? "TRUE" : "FALSE") << "</ntsc></rate>";

            bool fileWritten = false;
            auto fileElement = [&]()
            {
                std::stringstream f;
                if (!fileWritten)
                {
                    fileWritten = true;
                    f << "<file id=\"file-1\"><name>" << xmlEscape(clipName) << "</name>"
                        << "<pathurl>" << xmlEscape(pathURL(p.path.get())) << "</pathurl>"
                        << rate.str() << "<duration>" << duration << "</duration>"
                        << "<timecode>" << rate.str() << "<string>" << timecode(range.first, tb.first, drop)
                        << "</string><frame>" << range.first << "</frame>"
                        << "<displayformat>" << display << "</displayformat></timecode>"
                        << "<media><video>" << videoFormat.str() << "</video>";
                    if (audioTracks > 0)
                    {
                        f << "<audio><samplecharacteristics><depth>16</depth><samplerate>"
                            << info.audio.sampleRate << "</samplerate></samplecharacteristics>"
                            << "<channelcount>" << channels << "</channelcount></audio>";
                    }
                    f << "</media></file>";
                }
                else
                {
                    f << "<file id=\"file-1\"/>";
                }
                return f.str();
            };
            // The picture is clip item N, and its sound N-a1 and N-a2.
            auto links = [&](int id)
            {
                std::stringstream l;
                if (audioTracks > 0)
                {
                    l << "<link><linkclipref>clipitem-" << id << "</linkclipref><mediatype>video</mediatype>"
                        << "<trackindex>1</trackindex><clipindex>" << id << "</clipindex></link>";
                    for (int t = 1; t <= audioTracks; ++t)
                    {
                        l << "<link><linkclipref>clipitem-" << id << "-a" << t << "</linkclipref>"
                            << "<mediatype>audio</mediatype><trackindex>" << t << "</trackindex><clipindex>"
                            << id << "</clipindex></link>";
                    }
                }
                return l.str();
            };
            std::vector<std::stringstream> audioItems(audioTracks);
            auto audioClipItems = [&](int id, const std::string& name, int64_t start, int64_t end,
                int64_t in, int64_t out)
            {
                for (int t = 1; t <= audioTracks; ++t)
                {
                    audioItems[t - 1] << "<clipitem id=\"clipitem-" << id << "-a" << t << "\"><name>"
                        << xmlEscape(name) << "</name><enabled>TRUE</enabled><duration>" << duration
                        << "</duration>" << rate.str()
                        << "<start>" << start << "</start><end>" << end << "</end>"
                        << "<in>" << in << "</in><out>" << out << "</out><file id=\"file-1\"/>"
                        << "<sourcetrack><mediatype>audio</mediatype><trackindex>" << t
                        << "</trackindex></sourcetrack>" << links(id) << "</clipitem>\n";
                }
            };
            auto clipItem = [&](int id, const std::string& name, int64_t start, int64_t end,
                int64_t in, int64_t out, const std::string& label, const std::string& note)
            {
                std::stringstream c;
                c << "<clipitem id=\"clipitem-" << id << "\"><name>" << xmlEscape(name) << "</name>"
                    << "<enabled>TRUE</enabled><duration>" << duration << "</duration>" << rate.str()
                    << "<start>" << start << "</start><end>" << end << "</end>"
                    << "<in>" << in << "</in><out>" << out << "</out>"
                    << fileElement();
                if (!label.empty())
                {
                    c << "<labels><label2>" << label << "</label2></labels>";
                }
                if (!note.empty())
                {
                    c << "<comments><mastercomment1>" << xmlEscape(note) << "</mastercomment1></comments>";
                }
                c << links(id) << "</clipitem>\n";
                audioClipItems(id, name, start, end, in, out);
                return c.str();
            };

            std::stringstream items;
            std::stringstream sequenceMarkers;
            int64_t sequenceDuration = 0;
            if (markers)
            {
                items << clipItem(1, clipName, 0, duration, 0, duration, std::string(), std::string());
                sequenceDuration = duration;
                for (const auto& s : segments)
                {
                    const Tag tag = tagOf(s);
                    sequenceMarkers << "<marker><name>" << xmlEscape(s.name) << "</name>"
                        << "<comment>" << xmlEscape(s.note.empty() ? tag.name : tag.name + ": " + s.note) << "</comment>"
                        << "<in>" << (s.start - range.first) << "</in>"
                        << "<out>" << (s.end - range.first + 1) << "</out></marker>\n";
                }
            }
            else
            {
                int id = 1;
                for (const auto& s : segments)
                {
                    const Tag tag = tagOf(s);
                    const int64_t in = s.start - range.first;
                    const int64_t out = s.end - range.first + 1;
                    items << clipItem(
                        id++,
                        s.name + " " + tag.name,
                        sequenceDuration,
                        sequenceDuration + out - in,
                        in,
                        out,
                        premiereLabel(tag.color),
                        s.note);
                    sequenceDuration += out - in;
                }
            }

            std::stringstream ss;
            ss << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE xmeml>\n";
            ss << "<xmeml version=\"4\">\n<sequence id=\"sequence-1\">\n";
            ss << "<name>" << xmlEscape(seqName) << "</name>\n";
            ss << "<duration>" << sequenceDuration << "</duration>\n" << rate.str() << "\n";
            const int64_t seqStart = markers && range.first > 0 ? range.first : hourFrame(tb.first, drop);
            ss << "<timecode>" << rate.str() << "<string>" << timecode(seqStart, tb.first, drop)
                << "</string><frame>" << seqStart << "</frame><displayformat>" << display << "</displayformat></timecode>\n";
            ss << "<media><video>";
            if (!videoFormat.str().empty())
            {
                ss << "<format>" << videoFormat.str() << "</format>";
            }
            ss << "<track>\n" << items.str() << "</track></video>\n";
            if (audioTracks > 0)
            {
                ss << "<audio>";
                for (int t = 1; t <= audioTracks; ++t)
                {
                    ss << "<track>\n" << audioItems[t - 1].str() << "<outputchannelindex>" << t
                        << "</outputchannelindex></track>\n";
                }
                ss << "</audio>";
            }
            ss << "</media>\n";
            ss << sequenceMarkers.str();
            ss << "</sequence>\n</xmeml>\n";

            std::ofstream file(ftk::toFileSystem(outPath));
            if (!file.is_open())
                return "Error: cannot write " + outPath;
            file << ss.str();
            return outPath;
        }
    }
}
