#pragma once

#include "skin/SkinComponentBindings.h"
#include "skin/SkinManager.h"
#include "ui/JuceSkinAdapter.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

class SkinLibraryPanel final : private juce::MouseListener
{
public:
    using StatusCallback = std::function<void (const juce::String&, bool isError)>;
    using ActionCallback = std::function<void()>;
    using CopyDetails = std::function<void (const juce::String&)>;

    SkinLibraryPanel (SkinManager&, JuceSkinAdapter* = nullptr);
    ~SkinLibraryPanel() override;

    ActionCallback onContentHeightChanged;
    void refresh();
    void importFile (const juce::File&);
    void setDeveloperDirectory (const juce::File&);
    void setStatusCallback (StatusCallback);
    void setImportCallback (ActionCallback);
    void setChooseDeveloperDirectoryCallback (ActionCallback);
    void addTo (juce::Component&);
    void bind (SkinComponentBindings&, SkinValidationReport&);
    void setVisible (bool);
    void updateErrorVisibility();
    [[nodiscard]] juce::PopupMenu createActionsMenu (bool recoveryOnly, CopyDetails);
    [[nodiscard]] juce::String errorDetails() const;
    [[nodiscard]] juce::String errorSummary() const;
    [[nodiscard]] bool hasError() const noexcept { return failure.has_value(); }
    [[nodiscard]] uint64_t errorSequence() const noexcept { return failure ? failure->sequence : 0; }
    [[nodiscard]] juce::Component* inlineErrorControl() noexcept;

    [[nodiscard]] juce::Component& libraryControl() noexcept;
    [[nodiscard]] juce::Label& headingControl() noexcept;
    [[nodiscard]] juce::TextButton& importControl() noexcept;
    [[nodiscard]] juce::TextButton& removeControl() noexcept;
    [[nodiscard]] juce::TextButton& previewControl() noexcept;
    [[nodiscard]] juce::TextButton& applyControl() noexcept;
    [[nodiscard]] juce::TextButton& cancelPreviewControl() noexcept;
    [[nodiscard]] juce::TextButton& reloadControl() noexcept;
    [[nodiscard]] int skinCount() const noexcept;
    [[nodiscard]] std::optional<SkinSelection> selectedSkin() const;
    bool selectSkin (const SkinSelection&);
    [[nodiscard]] int libraryScrollPosition() const noexcept;

private:
    class SkinListView;

    enum class Action { importSkin, preview, remove, apply, chooseDeveloperFolder, reloadDeveloperFolder };
    struct Operation
    {
        Action action;
        juce::File path;
        SkinSelection selection;

        bool operator== (const Operation&) const = default;
    };

    struct Failure
    {
        Operation operation;
        juce::String subject, firstError, code, diagnostics;
        uint64_t sequence;
        [[nodiscard]] juce::String actionName() const;
        [[nodiscard]] juce::String title() const;
    };

    void previewSelected();
    void removeSelected();
    void applyPreview();
    void cancelPreview();
    void reloadDeveloperSkin();
    void retryFailedOperation();
    void dismissError();
    void perform (const Operation&);
    void showActions (juce::Component&, bool recoveryOnly);
    void mouseUp (const juce::MouseEvent&) override;
    [[nodiscard]] bool canRetry (const Operation&) const;
    void updateActions();
    [[nodiscard]] bool isPlaced (const juce::Component&) const;

    SkinManager& manager;
    StatusCallback statusCallback;
    ActionCallback importCallback;
    ActionCallback chooseDeveloperDirectoryCallback;
    juce::Component::SafePointer<juce::Component> layoutParent;
    std::optional<Failure> failure;
    uint64_t failureSequence = 0;
    juce::Label headingLabel;
    std::unique_ptr<SkinListView> library;
    juce::Label errorLabel;
    juce::TextButton importButton;
    juce::TextButton removeButton;
    juce::TextButton previewButton;
    juce::TextButton applyButton;
    juce::TextButton cancelPreviewButton;
    juce::TextButton actionsButton;
    juce::TextButton reloadButton;
};
