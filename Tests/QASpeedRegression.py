"""Portable source-level regression checks; not a Windows IPC/runtime test."""
from pathlib import Path
root = Path(__file__).resolve().parents[1]
qa = (root/'Source/UI/AutomatedQA.h').read_text()
layout = (root/'Source/UI/ModuleStructureQA.cpp').read_text()
assert 'JoinMonitor' not in qa
assert 'std::thread([session, hp, cp]' in qa
assert 'if (!session->load()) cp->cancel()' in qa
assert 'persist("running-test")' not in qa
assert 'now - lastCheckpoint < 5000' in qa
assert 'logLines.size() - 80' in qa
assert 'now - lastPreview < 200' in qa
assert 'qa.fullLog()' in qa and 'qareport::json(diagnostics, fullLog()' in qa
assert 'AutomatedQA qa(true)' in qa
assert 'will retry on resume' in qa
assert 'elapsedMs' in qa
assert 'for (float scale : {1.f, 1.5f, 2.f})' in layout
assert 'for (bool expanded : {false,true})' in layout
assert 'juce::Point<int>(1920,1080)' in layout
assert 'else editor->setBounds(0,0,size.x,size.y)' in layout
print('PASS: 14 source-level regression checks; Windows runtime not tested')
