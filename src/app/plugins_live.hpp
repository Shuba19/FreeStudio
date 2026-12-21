#pragma once
/// `freestudio-cli plugins play ...`: live playing through sandboxed plugins (argv after "play").
int pluginsPlay(int argc, char** argv);
/// `freestudio-cli plugins render-inst ...`: an instrument chain rendered offline with a short phrase.
int pluginsRenderInst(int argc, char** argv);
/// `freestudio-cli plugins doctor`: native vs. bridged plugins, Wine and yabridge status.
int pluginsDoctor();
