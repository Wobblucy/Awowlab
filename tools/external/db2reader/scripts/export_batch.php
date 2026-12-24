<?php
// export_batch.php - Batch export all DB2 files from a folder
//
// Changed from example.php in erorus/db2 (Apache License 2.0, see ../LICENSE):
// it walks a folder of .db2 files and writes every record of each to a text
// or CSV file instead of printing a sample.
//
// 12.2 retired the SpellName table and put the name first in Spell. A text row
// joins its fields with commas and names contain commas, so the name cannot be
// cut back out of spell.txt afterwards. When a folder holds that Spell and no
// spellname.db2, this also writes the spellname export the tools read, from
// the name field while it is still separate.

if ($argc < 3) {
    echo "Usage: php export_batch.php <source_folder> <target_folder> [options]\n";
    echo "\nOptions:\n";
    echo "  --csv          Export as CSV instead of text\n";
    echo "  --keep-name    Keep original filename without _export suffix\n";
    echo "  --recursive    Process subdirectories\n";
    echo "\nExamples:\n";
    echo "  php export_batch.php \"C:\\db2files\" \"C:\\output\"\n";
    echo "  php export_batch.php \"C:\\db2files\" \"C:\\output\" --csv\n";
    echo "  php export_batch.php \"C:\\db2files\" \"C:\\output\" --keep-name --recursive\n";
    exit(1);
}

require_once __DIR__ . '/src/autoload.php';
use \Erorus\DB2\Reader;

$sourceFolder = rtrim($argv[1], '/\\');
$targetFolder = rtrim($argv[2], '/\\');
$exportAsCsv = in_array('--csv', $argv);
$keepName = in_array('--keep-name', $argv);
$recursive = in_array('--recursive', $argv);

// Create target folder if needed
if (!is_dir($targetFolder)) {
    if (!mkdir($targetFolder, 0777, true)) {
        echo "Error: Could not create target folder: $targetFolder\n";
        exit(1);
    }
}

// Validate source folder
if (!is_dir($sourceFolder)) {
    echo "Error: Source folder does not exist: $sourceFolder\n";
    exit(1);
}

$total = 0;
$success = 0;
$failed = 0;

echo "Starting DB2 export process...\n";
echo "Source: $sourceFolder\n";
echo "Target: $targetFolder\n";
echo "Format: " . ($exportAsCsv ? "CSV" : "TXT") . "\n";
echo "Recursive: " . ($recursive ? "Yes" : "No") . "\n";
echo "================================\n";

// Function to get all db2 files
function getDb2Files($dir, $recursive) {
    $files = [];

    if ($recursive) {
        $iterator = new RecursiveIteratorIterator(
            new RecursiveDirectoryIterator($dir, RecursiveDirectoryIterator::SKIP_DOTS),
            RecursiveIteratorIterator::SELF_FIRST
        );

        foreach ($iterator as $file) {
            if ($file->isFile() && strtolower($file->getExtension()) === 'db2') {
                $files[] = $file->getPathname();
            }
        }
    } else {
        $pattern = $dir . DIRECTORY_SEPARATOR . '*.db2';
        $files = glob($pattern);
    }

    return $files;
}

$db2Files = getDb2Files($sourceFolder, $recursive);

if (empty($db2Files)) {
    echo "No .db2 files found in source folder.\n";
    exit(0);
}

echo "Found " . count($db2Files) . " DB2 file(s)\n\n";

foreach ($db2Files as $db2File) {
    $filename = basename($db2File);

    if ($keepName) {
        $outputName = str_replace('.db2', ($exportAsCsv ? '.csv' : '.txt'), $filename);
    } else {
        $outputName = str_replace('.db2', '_export' . ($exportAsCsv ? '.csv' : '.txt'), $filename);
    }

    $outputPath = $targetFolder . DIRECTORY_SEPARATOR . $outputName;

    echo "Processing: $filename\n";
    echo "Output: $outputName\n";

    try {
        $reader = new Reader($db2File);
        ob_start();

        echo "Layout: ", dechex($reader->getLayoutHash()), "\n";

        // Before 12.2 Spell held three text fields and the names had their own table
        $deriveNames = !$exportAsCsv
            && strtolower($filename) === 'spell.db2'
            && $reader->getFieldCount() === 4
            && !file_exists(dirname($db2File) . DIRECTORY_SEPARATOR . 'spellname.db2');
        $names = $deriveNames ? [] : null;

        // A table is stored in sections, each in id order, and the sections of
        // content still under wraps follow the rest. Rows are written in id
        // order over the whole table, which the tools that read text fields
        // spanning several lines rely on to tell where a row starts.
        $rows = [];
        $sorted = true;
        $lastId = -1;
        foreach ($reader->generateRecords() as $id => $record) {
            if ($deriveNames) {
                $names[] = [$id, $id . ": " . reset($record) . "\n"];
            }
            $cols = [];
            foreach ($record as $colName => $colVal) {
                if (is_array($colVal)) {
                    $cols[] = $exportAsCsv ? '"[' . implode(',', $colVal) . ']"' : '[' . implode(',', $colVal) . ']';
                } else {
                    $cols[] = $colVal;
                }
            }
            // CSV: id,field,...   Text (as example.php): "id: field,..."
            $rows[] = [$id, $id . ($exportAsCsv ? ',' : ': ') . implode(',', $cols) . "\n"];
            if ($id < $lastId) $sorted = false;
            $lastId = $id;
        }
        $recordCount = count($rows);
        $byId = function ($a, $b) { return $a[0] <=> $b[0]; };
        if (!$sorted) {
            usort($rows, $byId);   // stable, so rows sharing an id keep their order
            if ($deriveNames) usort($names, $byId);
        }
        foreach ($rows as $row) {
            echo $row[1];
        }
        unset($rows);

        $content = ob_get_clean();
        file_put_contents($outputPath, $content);

        $fileSize = filesize($outputPath);
        $fileSizeKB = number_format($fileSize / 1024, 2);

        echo "[SUCCESS] Size: {$fileSizeKB} KB, Records: $recordCount\n";

        if ($deriveNames) {
            $namesName = 'spellname' . ($keepName ? '' : '_export') . '.txt';
            file_put_contents($targetFolder . DIRECTORY_SEPARATOR . $namesName,
                "Layout: " . dechex($reader->getLayoutHash()) . "\n" . implode('', array_column($names, 1)));
            echo "Also wrote $namesName: spell names from the first field of $filename\n";
        }
        $success++;

    } catch (Exception $e) {
        ob_end_clean();
        echo "[FAILED] Error: " . $e->getMessage() . "\n";
        $failed++;
    }

    $total++;
    echo "\n";
}

echo "================================\n";
echo "Export complete!\n";
echo "Total files processed: $total\n";
echo "Successful: $success\n";
echo "Failed: $failed\n";
echo "================================\n";
