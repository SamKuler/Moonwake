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

        beginTest ("autosave notices persist independently of transient notices and other errors");
        {
            using Source = StatusFeedback::ErrorSource;
            StatusFeedback feedback;
            feedback.showSuccess ("Export completed", 1.0);
            expect (! feedback.expireSuccess (7.9));
            expect (feedback.expireSuccess (8.0));
            expect (feedback.message().isEmpty());

            expect (feedback.setError (Source::autoSave, "State folder is read-only"));
            feedback.showSuccess ("Export completed", 9.0);
            expect (! feedback.expireSuccess (120.0));
            expectEquals (feedback.message(), juce::String ("State folder is read-only"));
            expect (feedback.setError (Source::remotePlayback, "Connection lost"));
            expectEquals (feedback.message(), juce::String ("Connection lost"));
            expect (feedback.setError (Source::remotePlayback, {}));
            expectEquals (feedback.message(), juce::String ("State folder is read-only"));
            expect (feedback.setError (Source::operation, "Import failed"));
            expect (feedback.setError (Source::autoSave, {}));
            expectEquals (feedback.message(), juce::String ("Import failed"));
            expect (feedback.dismissError (feedback.error()->sequence));
            expect (feedback.message().isEmpty());
        }

        beginTest ("dismiss acknowledges repeated autosave failures until the error changes or recurs");
        {
            using Source = StatusFeedback::ErrorSource;
            StatusFeedback feedback;
            expect (feedback.setError (Source::autoSave, "State folder is read-only"));
            const auto dismissed = feedback.error()->sequence;
            expect (feedback.dismissError (dismissed));
            expect (! feedback.setError (Source::autoSave, "State folder is read-only"));
            expect (feedback.message().isEmpty());

            expect (feedback.setError (Source::autoSave, {}));
            expect (feedback.setError (Source::autoSave, "State folder is read-only"));
            expect (! feedback.dismissError (dismissed));
            expectEquals (feedback.message(), juce::String ("State folder is read-only"));
        }

        beginTest ("Escape dismisses the visible error when a skin omits notification actions");
        {
            using Source = StatusFeedback::ErrorSource;
            StatusFeedback feedback;
            expect (feedback.setError (Source::autoSave, "State folder is read-only"));
            expect (feedback.setError (Source::remotePlayback, "Connection lost"));
            expect (! feedback.dismissFromEscape (true));
            expectEquals (feedback.message(), juce::String ("Connection lost"));
            expect (feedback.dismissFromEscape (false));
            expectEquals (feedback.message(), juce::String ("State folder is read-only"));
            expect (! feedback.setError (Source::remotePlayback, "Connection lost"));
            expect (feedback.setError (Source::autoSave, {}));
            expect (feedback.message().isEmpty());
            feedback.showSuccess ("Export completed", 1.0);
            expect (feedback.dismissFromEscape (false));
            expect (feedback.message().isEmpty());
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
