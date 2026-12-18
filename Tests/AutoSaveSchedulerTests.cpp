#include <juce_core/juce_core.h>

#include "app/AutoSaveScheduler.h"
#include "ui/StatusFeedback.h"

namespace
{
class AutoSaveSchedulerTests final : public juce::UnitTest
{
public:
    AutoSaveSchedulerTests() : UnitTest ("AutoSaveScheduler", "app") {}

    void runTest() override
    {
        beginTest ("debounces revisions and acknowledges successful saves");
        {
            AutoSaveScheduler scheduler;
            expect (! scheduler.observe (0, 0.0));
            expect (! scheduler.observe (1, 0.1));
            expect (! scheduler.observe (2, 0.8));
            expect (! scheduler.observe (2, 1.79));
            expect (scheduler.observe (2, 1.8));
            expect (! scheduler.observe (2, 2.0));
            scheduler.acknowledge (2, 2.0, true);
            expect (! scheduler.observe (2, 2.1));
        }

        beginTest ("retries failures without rewriting clean state");
        {
            AutoSaveScheduler scheduler;
            expect (! scheduler.observe (1, 0.0));
            expect (scheduler.observe (1, 1.0));
            scheduler.acknowledge (1, 1.0, false);
            expect (! scheduler.observe (1, 5.99));
            expect (scheduler.observe (1, 6.0));
            scheduler.acknowledge (1, 6.0, true);
            expect (! scheduler.observe (1, 21.0));
        }

        beginTest ("caps save latency while changes continue");
        {
            AutoSaveScheduler scheduler;
            expect (! scheduler.observe (1, 10.0));
            expect (! scheduler.observe (2, 10.8));
            expect (! scheduler.observe (3, 18.0));
            expect (! scheduler.observe (4, 24.9));
            expect (scheduler.observe (4, 25.0));
        }

        beginTest ("clock rollback resets scheduling safely");
        {
            AutoSaveScheduler scheduler;
            expect (! scheduler.observe (4, 100.0));
            expect (! scheduler.observe (4, 10.0));
            expect (scheduler.observe (4, 11.0));
        }

        beginTest ("A later success gets its own three-second reading time");
        {
            StatusFeedback feedback;
            feedback.showSuccess ("Export completed", 1.0);
            expect (! feedback.expire (3.9));
            feedback.showSuccess ("Playlist imported", 3.9);
            expect (! feedback.expire (4.0));
            expect (feedback.expire (6.9));
            expect (feedback.message().isEmpty());
        }

        beginTest ("Errors have six seconds even when the same failure is polled repeatedly");
        {
            using Source = StatusFeedback::ErrorSource;
            StatusFeedback feedback;
            feedback.showSuccess ("Export completed", 1.0);
            expect (feedback.setError (Source::autoSave, "State folder is read-only", 2.0));
            feedback.showSuccess ("Playlist imported", 3.0);
            expect (! feedback.expire (5.0));
            expect (! feedback.setError (Source::autoSave, "State folder is read-only", 7.0));
            expectEquals (feedback.message(), juce::String ("State folder is read-only"));
            expect (! feedback.expire (7.99));
            expect (feedback.expire (8.0));
            expect (! feedback.setError (Source::autoSave, "State folder is read-only", 9.0));
            expect (feedback.message().isEmpty());
            feedback.showSuccess ("Export completed", 10.0);
            expect (feedback.setError (Source::autoSave, {}, 11.0));
            expect (feedback.expire (13.0));
        }

        beginTest ("Wrapped notifications gain bounded reading time without delaying the next short message");
        {
            StatusFeedback feedback;
            feedback.showSuccess ("Playlist imported", 0.0);
            expect (! feedback.expire (3.0, 3));
            expect (feedback.expire (5.0, 3));
            feedback.setError (StatusFeedback::ErrorSource::autoSave, "Save failed", 5.0);
            feedback.setError (StatusFeedback::ErrorSource::operation, "Import failed", 6.0);
            expect (! feedback.expire (16.99, 30));
            expect (feedback.expire (17.0, 30));
            expect (! feedback.expire (22.99));
            expect (feedback.expire (23.0));
        }

        beginTest ("Each pending error gets reading time when it becomes visible");
        {
            using Source = StatusFeedback::ErrorSource;
            StatusFeedback feedback;
            feedback.setError (Source::autoSave, "Save failed", 0.0);
            feedback.setError (Source::remotePlayback, "Connection lost", 1.0);
            feedback.setError (Source::operation, "Import failed", 2.0);
            expect (feedback.setError (Source::remotePlayback, {}, 5.0));
            expect (! feedback.expire (7.99));
            expect (feedback.expire (8.0));
            expectEquals (feedback.message(), juce::String ("Save failed"));
            expect (! feedback.expire (13.99));
            expect (feedback.expire (14.0));
            expect (feedback.message().isEmpty());
            expect (feedback.setError (Source::operation, "Import failed", 15.0));
            expect (feedback.expire (21.0));
        }

        beginTest ("Dismiss acknowledges a background failure until it changes or recurs");
        {
            using Source = StatusFeedback::ErrorSource;
            StatusFeedback feedback;
            expect (feedback.setError (Source::autoSave, "State folder is read-only"));
            expect (feedback.dismissCurrent());
            expect (! feedback.setError (Source::autoSave, "State folder is read-only"));
            expect (feedback.message().isEmpty());
            expect (feedback.setError (Source::autoSave, "Disk full"));
            expectEquals (feedback.message(), juce::String ("Disk full"));
            expect (feedback.setError (Source::autoSave, {}));
            expect (feedback.setError (Source::autoSave, "Disk full"));
            expectEquals (feedback.message(), juce::String ("Disk full"));
        }

        beginTest ("Dismiss only acknowledges the current notice, independent of the skin");
        {
            using Source = StatusFeedback::ErrorSource;
            StatusFeedback feedback;
            expect (feedback.setError (Source::autoSave, "State folder is read-only"));
            expect (feedback.setError (Source::remotePlayback, "Connection lost"));
            expect (feedback.dismissCurrent());
            expectEquals (feedback.message(), juce::String ("State folder is read-only"));
            expect (! feedback.setError (Source::remotePlayback, "Connection lost"));
            expect (feedback.setError (Source::autoSave, {}));
            expect (feedback.message().isEmpty());
            feedback.showSuccess ("Export completed", 1.0);
            expect (feedback.dismissCurrent());
            expect (feedback.message().isEmpty());
            expect (! feedback.dismissCurrent());
        }

        beginTest ("Preference stores clear their own errors even when the diagnostic text matches");
        {
            using Source = StatusFeedback::ErrorSource;
            StatusFeedback feedback;
            expect (feedback.setError (Source::operation, "Playlist export failed"));
            const juce::String detail = "Preferences could not be saved";
            expect (feedback.setError (Source::desktopPreferences, detail));
            const auto desktopNotice = feedback.error()->sequence;
            expect (feedback.setError (Source::lyricsPreferences, detail));
            expect (feedback.setError (Source::lyricsPreferences, {}));
            expect (feedback.error() != nullptr && feedback.error()->sequence == desktopNotice);
            expect (feedback.setError (Source::desktopPreferences, {}));
            expectEquals (feedback.message(), juce::String ("Playlist export failed"));
        }

        beginTest ("A recovered skin layout leaves errors from other sources visible");
        {
            using Source = StatusFeedback::ErrorSource;
            StatusFeedback feedback;
            expect (feedback.setError (Source::searchHistory, "Search history backup could not be refreshed"));
            expect (feedback.setError (Source::skinLayout, "Skin layout could not be applied"));
            expect (feedback.setError (Source::skinLayout, {}));
            expectEquals (feedback.message(), juce::String ("Search history backup could not be refreshed"));
            expect (feedback.setError (Source::searchHistory, {}));
            expect (feedback.message().isEmpty());
        }
    }
};

AutoSaveSchedulerTests autoSaveSchedulerTests;
} // namespace
