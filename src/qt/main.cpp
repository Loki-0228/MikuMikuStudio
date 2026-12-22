#include "editor.hpp"
#include "theme.hpp"
#include <QApplication>
#include <QCommandLineParser>
#include <QVulkanInstance>
#include <iostream>

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    app.setApplicationName("MikuMikuStudio");
    mikumikustudio::desktop::ApplyMikuTheme(app);
    QCommandLineParser cli;
    cli.addHelpOption();
    cli.addOption({"allow-software", "Allow a software Vulkan device."});
    cli.addPositionalArgument("model", "PMX model", "[model.pmx]");
    cli.addPositionalArgument("motion", "VMD model motion", "[motion.vmd]");
    cli.process(app);
    const auto positional = cli.positionalArguments();
    if (positional.size() > 2) cli.showHelp(2);

    QVulkanInstance instance;
    instance.setApiVersion(QVersionNumber(1, 0, 0));
    if (!instance.create()) {
        std::cerr << "Cannot create Vulkan instance (" << instance.errorCode() << ")\n";
        return 1;
    }
    mikumikustudio::desktop::Editor editor(instance, cli.isSet("allow-software"));
    if ((!positional.empty() && !editor.OpenModel(positional.at(0))) ||
        (positional.size() > 1 && !editor.OpenMotion(positional.at(1)))) {
        std::cerr << editor.Error().toStdString() << '\n';
        return 1;
    }
    editor.show();
    return app.exec();
} catch (const std::exception& e) {
    std::cerr << "mms_editor: " << e.what() << '\n';
    return 1;
}
